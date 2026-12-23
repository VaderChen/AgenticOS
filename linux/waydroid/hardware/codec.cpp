// 保留客體同版本的原廠參數介面。通道忙碌或主機不支援時使用原解碼器。
#include <SimpleC2Component.h>
#include <C2ComponentFactory.h>
#include <C2Config.h>
#include <C2PlatformSupport.h>
#include <android/log.h>
#include "video_receive.h"
#include <map>
#include <dlfcn.h>
#include <fcntl.h>

namespace {
using namespace android;
using std::shared_ptr;
struct Channel {
    int fd = -1;
    ~Channel() { closePort(); }
    void closePort() {
        if (fd >= 0)
            close(fd);
        fd = -1;
    }
    bool request(unsigned op, VideoReply &reply, const void *data = nullptr, size_t size = 0) {
        VideoRequest r = {VIDEO_V1, op, HEVC, (uint32_t)size};
        if (fd < 0 || size > MAX_PACKET || !sendAll(fd, &r, sizeof r) || !sendAll(fd, data, size) ||
            !recvAll(fd, &reply, sizeof reply) || reply.magic != VIDEO_V1 || reply.status) {
            closePort();
            return false;
        }
        return true;
    }
};

class Decoder final : public SimpleC2Component {
    Channel port;
    unsigned width = 0, height = 0;
    aos_video::FrameReader reader;
    // 解碼順序和顯示順序可能不同。保留有限張圖形緩衝，不複製影格像素。
    using Order = std::pair<int64_t, uint64_t>;
    std::map<Order, shared_ptr<C2Buffer>> pending;
    int64_t last = INT64_MIN;
    unsigned reordered = 0;
    void releaseFirst() {
        auto it = pending.begin();
        uint64_t index = it->first.second;
        auto buffer = std::move(it->second);
        pending.erase(it);
        finish(index, [buffer](const std::unique_ptr<C2Work> &ready) {
            auto &out = ready->worklets.front()->output;
            out.ordinal = ready->input.ordinal;
            out.buffers = {buffer};
            ready->workletsProcessed = 1;
            ready->result = C2_OK;
        });
    }
    void drainFrames() {
        while (!pending.empty())
            releaseFirst();
    }
    void discardFrames() {
        pending.clear();
        last = INT64_MIN;
    }

  public:
    Decoder(const shared_ptr<C2ComponentInterface> &api, int fd) : SimpleC2Component(api) { port.fd = fd; }
    ~Decoder() override { onRelease(); }
    c2_status_t onInit() override { return C2_OK; }
    c2_status_t onStop() override {
        VideoReply r;
        discardFrames();
        width = height = 0;
        return port.request(VIDEO_OPEN, r) ? C2_OK : C2_CORRUPTED;
    }
    void onReset() override { onStop(); }
    void onRelease() override {
        VideoReply r;
        if (reordered)
            __android_log_print(ANDROID_LOG_INFO, "AOSCodec", "reordered=%u", reordered);
        reordered = 0;
        discardFrames();
        port.request(VIDEO_CLOSE, r);
        port.closePort();
    }
    c2_status_t onFlush_sm() override {
        VideoReply r;
        discardFrames();
        return port.request(VIDEO_FLUSH, r) ? C2_OK : C2_CORRUPTED;
    }
    c2_status_t drain(uint32_t mode, const shared_ptr<C2BlockPool> &) override {
        if (mode == DRAIN_CHAIN)
            return C2_OMITTED;
        drainFrames();
        return C2_OK;
    }
    void process(const std::unique_ptr<C2Work> &work, const shared_ptr<C2BlockPool> &pool) override {
        auto &in = work->input;
        auto &out = work->worklets.front()->output;
        work->workletsProcessed = 1;
        work->result = C2_OK;
        out.ordinal = in.ordinal;
        out.flags = static_cast<C2FrameData::flags_t>(in.flags & C2FrameData::FLAG_END_OF_STREAM);
        out.buffers.clear();
        if (out.flags & C2FrameData::FLAG_END_OF_STREAM)
            drainFrames();
        if (in.buffers.empty())
            return;
        work->result = C2_CORRUPTED;
        auto blocks = in.buffers[0]->data().linearBlocks();
        if (blocks.size() != 1)
            return;
        auto view = blocks.front().map().get();
        if (view.error())
            return;
        VideoReply r;
        if (!port.request(VIDEO_DATA, r, view.data(), view.capacity()))
            return;
        unsigned w = r.width, h = r.height;
        if (!w && !h) {
            work->result = C2_OK;
            return;
        }
        // 收到標頭後必須讀完整幀。配置或讀取失敗時丟棄通道，避免把剩餘像素當成新標頭。
        struct PendingFrame {
            Channel &channel;
            bool complete = false;
            ~PendingFrame() { if (!complete) channel.closePort(); }
        } payload{port};
        if (!w || !h || ((w | h) & 1) || w > 4096 || h > 4096 || w * h > MAX_PIXELS)
            return;
        if (width != w || height != h) {
            drainFrames();
            C2StreamPictureSizeInfo::output size(0u, w, h);
            std::vector<std::unique_ptr<C2SettingResult>> failures;
            if (intf()->config_vb({&size}, C2_MAY_BLOCK, &failures) != C2_OK)
                return;
            out.configUpdate.push_back(C2Param::Copy(size));
            width = w;
            height = h;
        }
        shared_ptr<C2GraphicBlock> block;
        C2MemoryUsage usage = {C2MemoryUsage::CPU_READ, C2MemoryUsage::CPU_WRITE};
        if (pool->fetchGraphicBlock((w + 127) & ~127, h, HAL_PIXEL_FORMAT_YV12, usage, &block) != C2_OK)
            return;
        {
            auto mapped = block->map().get();
            if (mapped.error() != C2_OK)
                return;
            auto layout = mapped.layout();
            auto dst = mapped.data();
            auto &y = layout.planes[C2PlanarLayout::PLANE_Y];
            auto &u = layout.planes[C2PlanarLayout::PLANE_U];
            auto &v = layout.planes[C2PlanarLayout::PLANE_V];
            if (layout.type != C2PlanarLayout::TYPE_YUV || !dst ||
                !reader.receive(port.fd, w, h, {dst[0], y.rowInc, y.colInc},
                                {dst[1], u.rowInc, u.colInc}, {dst[2], v.rowInc, v.colInc}))
                return;
            payload.complete = true;
        }
        auto picture = createGraphicBuffer(block, C2Rect(w, h));
        int64_t pts = in.ordinal.timestamp.peekll();
        if (pts < last && !reordered++)
            __android_log_print(ANDROID_LOG_INFO, "AOSCodec", "B-frame pts=%lld previous=%lld",
                                (long long)pts, (long long)last);
        last = pts;
        if (out.flags & C2FrameData::FLAG_END_OF_STREAM)
            out.buffers.push_back(picture);
        else {
            const Order key{pts, in.ordinal.frameIndex.peekull()};
            pending.emplace(key, picture);
            work->workletsProcessed = 0;
            if (pending.size() > 4) {
                if (pending.begin()->first == key) {
                    out.buffers.push_back(picture);
                    pending.erase(key);
                    work->workletsProcessed = 1;
                } else
                    releaseFirst();
            }
        }
        work->result = C2_OK;
    }
};

class Factory final : public C2ComponentFactory {
  public:
#ifdef AOS_APEX
    void *lib = dlopen("/apex/com.android.media.swcodec/lib64/" ORIGINAL,
                        RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
#else
    void *lib = dlopen("/system/lib64/" ORIGINAL, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
#endif
    CreateCodec2FactoryFunc create =
        lib ? (CreateCodec2FactoryFunc)dlsym(lib, "CreateCodec2Factory") : nullptr;
    DestroyCodec2FactoryFunc destroy =
        lib ? (DestroyCodec2FactoryFunc)dlsym(lib, "DestroyCodec2Factory") : nullptr;
    C2ComponentFactory *base = create && destroy ? create() : nullptr;
    ~Factory() override {
        if (base)
            destroy(base);
        if (lib)
            dlclose(lib);
    }
    c2_status_t createInterface(c2_node_id_t id, shared_ptr<C2ComponentInterface> *api,
                                InterfaceDeleter d) override {
        return base->createInterface(id, api, d);
    }
    c2_status_t createComponent(c2_node_id_t id, shared_ptr<C2Component> *result,
                                ComponentDeleter d) override {
        Channel port;
        port.fd = open("/dev/aos-video", O_RDWR | O_CLOEXEC | O_NONBLOCK);
        VideoReply r;
        if (!port.request(VIDEO_OPEN, r))
            return base->createComponent(id, result, d);
        shared_ptr<C2ComponentInterface> api;
        auto status = base->createInterface(id, &api);
        if (status != C2_OK)
            return status;
        result->reset(new Decoder(api, port.fd), d);
        port.fd = -1;
        return C2_OK;
    }
};
} // namespace
extern "C" C2ComponentFactory *CreateCodec2Factory() {
    auto f = new Factory;
    if (f->base)
        return f;
    __android_log_print(ANDROID_LOG_ERROR, "AOSCodec", "%s 無法載入 %s", ORIGINAL, dlerror());
    delete f;
    return nullptr;
}
extern "C" void DestroyCodec2Factory(C2ComponentFactory *f) { delete f; }
