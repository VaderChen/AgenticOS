// 每個工作程序只持有匿名通訊端與自己的硬體解碼工作階段。
#import <VideoToolbox/VideoToolbox.h>
#include "video_planes.h"
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
using Bytes = std::vector<uint8_t>;

struct Decoder {
    VTDecompressionSessionRef session = nullptr;
    CMVideoFormatDescriptionRef format = nullptr;
    CVPixelBufferRef image = nullptr;
    Bytes sets[3];
    bool hevc = false;
    unsigned frames = 0;
    const bool trace = std::getenv("AGENTICOS_VIDEO_TRACE") &&
                       std::strcmp(std::getenv("AGENTICOS_VIDEO_TRACE"), "1") == 0;
    uint64_t lastSample = 0;
    size_t lastWidth = 0, lastHeight = 0;
    void flush() {
        if (session) {
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        if (format) {
            CFRelease(format);
            format = nullptr;
        }
        CVPixelBufferRelease(image);
        image = nullptr;
    }
    ~Decoder() { flush(); }
    void reset(bool h) {
        flush();
        for (auto &s : sets)
            s.clear();
        if (frames)
            fprintf(stderr, "AOS_VT codec=%s decoded=%u\n", hevc ? "HEVC" : "AVC", frames);
        hevc = h;
        frames = 0;
        lastSample = 0;
    }
    static void receive(void *ctx, void *, OSStatus status, VTDecodeInfoFlags, CVImageBufferRef pixel,
                        CMTime, CMTime) {
        if (status || !pixel)
            return;
        Decoder *self = static_cast<Decoder *>(ctx);
        CVPixelBufferRelease(self->image);
        self->image = CVPixelBufferRetain(pixel);
    }
    bool start() {
        if (session)
            return true;
        const uint8_t *ptr[3];
        size_t size[3];
        for (int i = 0; i < (hevc ? 3 : 2); ++i) {
            if (sets[i].empty())
                return false;
            ptr[i] = sets[i].data();
            size[i] = sets[i].size();
        }
        OSStatus rc =
            hevc ? CMVideoFormatDescriptionCreateFromHEVCParameterSets(nullptr, 3, ptr, size, 4, nullptr,
                                                                       &format)
                 : CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr, 2, ptr, size, 4, &format);
        if (rc)
            return false;
        auto dim = CMVideoFormatDescriptionGetDimensions(format);
        if (dim.width < 2 || dim.height < 2 || dim.width > 4096 || dim.height > 4096 ||
            uint64_t(dim.width) * dim.height > MAX_PIXELS)
            return false;
        NSDictionary *spec = @{
            (__bridge NSString *)
            kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder : @YES
        };
        NSDictionary *attrs = @{
            (__bridge NSString *)
            kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
        };
        VTDecompressionOutputCallbackRecord cb = {receive, this};
        rc = VTDecompressionSessionCreate(nullptr, format, (__bridge CFDictionaryRef)spec,
                                          (__bridge CFDictionaryRef)attrs, &cb, &session);
        CFTypeRef used = nullptr;
        if (!rc)
            rc = VTSessionCopyProperty(session,
                                       kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,
                                       nullptr, &used);
        bool hw = !rc && used && CFEqual(used, kCFBooleanTrue);
        if (used)
            CFRelease(used);
        fprintf(stderr, "AOS_VT codec=%s hw=%d size=%dx%d status=%d\n", hevc ? "HEVC" : "AVC", hw,
                dim.width, dim.height, (int)rc);
        if (!hw)
            flush();
        return hw;
    }
    // MediaCodec 送入 Annex B 或大端序長度的存取單元。
    bool decode(const Bytes &data, VideoReply &reply) {
        Bytes sample;
        bool slice = false;
        auto startCode = [&](size_t pos) -> size_t {
            if (pos + 3 > data.size() || data[pos] || data[pos + 1])
                return 0;
            if (data[pos + 2] == 1)
                return 3;
            return pos + 4 <= data.size() && !data[pos + 2] && data[pos + 3] == 1 ? 4 : 0;
        };
        bool annex = startCode(0);
        for (size_t i = 0; i < data.size();) {
            size_t end;
            if (annex) {
                auto prefix = startCode(i);
                if (!prefix)
                    return false;
                i += prefix;
                end = i;
                while (end < data.size() && !startCode(end))
                    ++end;
            } else {
                if (i + 4 > data.size())
                    return false;
                uint32_t length;
                memcpy(&length, &data[i], 4);
                i += 4;
                end = i + CFSwapInt32BigToHost(length);
            }
            if (end <= i || end > data.size())
                return false;
            int type = hevc ? (data[i] >> 1) & 63 : data[i] & 31;
            int index = type - (hevc ? 32 : 7);
            if (index >= 0 && index < (hevc ? 3 : 2)) {
                if (end - i > 65536)
                    return false;
                Bytes next(data.begin() + i, data.begin() + end);
                if (sets[index] != next) {
                    flush();
                    sets[index].swap(next);
                }
            } else {
                slice |= hevc ? type < 32 : type >= 1 && type <= 5;
                uint32_t len = CFSwapInt32HostToBig((uint32_t)(end - i));
                auto p = reinterpret_cast<uint8_t *>(&len);
                sample.insert(sample.end(), p, p + 4);
                sample.insert(sample.end(), data.begin() + i, data.begin() + end);
            }
            i = end;
        }
        if (!slice)
            return true;
        if (!start())
            return false;
        CMBlockBufferRef block = nullptr;
        CMSampleBufferRef sb = nullptr;
        size_t len = sample.size();
        OSStatus rc = CMBlockBufferCreateWithMemoryBlock(nullptr, sample.data(), len, kCFAllocatorNull,
                                                         nullptr, 0, len, 0, &block);
        if (!rc)
            rc = CMSampleBufferCreateReady(nullptr, block, format, 1, 0, nullptr, 1, &len, &sb);
        CVPixelBufferRelease(image);
        image = nullptr;
        if (!rc)
            rc = VTDecompressionSessionDecodeFrame(session, sb, 0, nullptr, nullptr);
        if (sb)
            CFRelease(sb);
        if (block)
            CFRelease(block);
        if (rc || !image || CVPixelBufferGetPlaneCount(image) != 2 ||
            CVPixelBufferGetPixelFormatType(image) != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
            return false;
        size_t w = CVPixelBufferGetWidth(image), h = CVPixelBufferGetHeight(image);
        if (!w || !h || ((w | h) & 1) || w > 4096 || h > 4096 || w * h > MAX_PIXELS)
            return false;
        reply.width = w;
        reply.height = h;
        return true;
    }
    bool respond(int fd, VideoReply reply) {
        if (!reply.width)
            return sendAll(fd, &reply, sizeof reply);
        if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly))
            return false;
        aos_video::Plane planes[2];
        for (unsigned p = 0; p < 2; ++p)
            planes[p] = {static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(image, p)),
                         CVPixelBufferGetBytesPerRowOfPlane(image, p),
                         CVPixelBufferGetHeightOfPlane(image, p)};
        bool sent = aos_video::sendFrame(fd, reply, planes);
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        CVPixelBufferRelease(image);
        image = nullptr;
        if (!sent)
            return false;
        frames++;
        // 只在測試時記錄實際送出的影像尺寸和單調時間，不保存影片資料。
        if (trace) {
            const size_t w = reply.width, h = reply.height;
            const auto now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            if (!lastSample || w != lastWidth || h != lastHeight || now - lastSample >= 1000000000) {
                fprintf(stderr, "AOS_VT_SAMPLE t_ns=%llu frame=%u size=%zux%zu\n",
                        static_cast<unsigned long long>(now), frames, w, h);
                lastSample = now;
                lastWidth = w;
                lastHeight = h;
            }
        }
        if (frames == 1)
            fprintf(stderr, "AOS_VT first_frame=1\n");
        return true;
    }
};

int main() {
    signal(SIGPIPE, SIG_IGN);
    Decoder decoder;
    Bytes packet;
    VideoRequest req;
    for (;;)
        @autoreleasepool {
            if (read(0, &req, 1) != 1 || !recvAll(0, (uint8_t *)&req + 1, sizeof req - 1))
                break;
            if (req.magic != VIDEO_V1 || req.length > MAX_PACKET)
                return 2;
            packet.resize(req.length);
            if (!recvAll(0, packet.data(), req.length))
                break;
            VideoReply r = {VIDEO_V1, 0, 0, 0};
            switch (req.op) {
            case VIDEO_OPEN:
                decoder.reset(req.hevc);
                r.status = !VTIsHardwareDecodeSupported(req.hevc ? kCMVideoCodecType_HEVC
                                                                 : kCMVideoCodecType_H264);
                break;
            case VIDEO_DATA:
                r.status = !decoder.decode(packet, r);
                break;
            case VIDEO_FLUSH:
                decoder.flush();
                break;
            case VIDEO_CLOSE:
                decoder.reset(false);
                break;
            default:
                return 2;
            }
            if (!decoder.respond(0, r))
                break;
        }
    decoder.reset(false);
}
