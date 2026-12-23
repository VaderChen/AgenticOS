// ANGLE 僅選 Metal。從客體接收具固定型別的 GLES 2 和 3.0 操作，拒絕原生指標。
#include "gl.h"
#include "command_stream.h"
#include "present.h"
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <sys/socket.h>
#include <sys/mman.h>
static std::string folder;

static void *gles, *egl;
static const char *channel;
template <class F> F proc(const char *name) {
    auto fn = (F)dlsym(name[0] == 'e' ? egl : gles, name);
    if (!fn) {
        fprintf(stderr, "缺少 %s\n", name);
        exit(2);
    }
    return fn;
}
#define API(name) ([] { static auto fn = proc<decltype(&name)>(#name); return fn; }())

struct Driver {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    uint64_t stream = 0;
    unsigned w = 0, h = 0, frames = 0;
    // 每個 EGL 工作階段單獨記帳，區分遊戲主畫面、HWUI 及其他背景視窗。
    unsigned pid = 0, uid = 0;
    uint64_t draws = 0, lastReport = 0;
    const bool trace = getenv("AGENTICOS_VIDEO_TRACE") && !strcmp(getenv("AGENTICOS_VIDEO_TRACE"), "1");
    void report(bool closing) {
        if (!frames || (!trace && !closing))
            return;
        using namespace std::chrono;
        uint64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
        if (!closing && now-lastReport < 500000000)
            return;
        lastReport = now;
        fprintf(stderr, "AOS_GPU t_ns=%llu lane=%s pid=%u uid=%u stream=%llu size=%ux%u draws=%llu swaps=%u final=%d\n",
                (unsigned long long)now, channel, pid, uid, (unsigned long long)stream,
                w, h, (unsigned long long)draws, frames, int(closing));
    }
    uint64_t rawBytes = 0, wireBytes = 0;
    unsigned encoded = 0, partial = 0, duplicates = 0;
    std::vector<uint8_t> history;
    PixelLayout pack, unpack;
    bool es3 = false;
    uint32_t nextFence = 0;
    std::unordered_map<uint32_t, GLsync> fences;
    uint32_t saveFence(GLsync f) {
        if (!f)
            return 0;
        do {
            ++nextFence;
        } while (!nextFence || fences.count(nextFence));
        fences[nextFence] = f;
        return nextFence;
    }
    GLsync fence(uint32_t id) {
        auto it = fences.find(id);
        return it != fences.end() ? it->second : nullptr;
    }
    size_t blockBytes(GLuint program, GLuint block, GLenum pname) {
        if (pname != GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES)
            return 4;
        GLint count = 0;
        API(glGetActiveUniformBlockiv)(program, block, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &count);
        return size_t(count) * 4;
    }
    std::vector<uint8_t> input, result;
    // 大畫格獨立對映，閒置時直接歸還頁面，不讓配置器保留尖峰容量。
    uint8_t *readback = nullptr;
    size_t mapped = 0;
    uint8_t *frameBuffer(size_t bytes) {
        if (bytes < 1024 * 1024 && !mapped) {
            result.resize(bytes);
            return result.data();
        }
        if (bytes > mapped) {
            void *p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
            if (p == MAP_FAILED)
                return nullptr;
            if (mapped)
                munmap(readback, mapped);
            readback = static_cast<uint8_t *>(p);
            mapped = bytes;
        }
        return readback;
    }
    void releaseBuffers() {
        std::vector<uint8_t>().swap(history);
        if (mapped) {
            munmap(readback, mapped);
            readback = nullptr;
            mapped = 0;
        }
        std::vector<uint8_t>().swap(result);
        std::vector<uint8_t>().swap(input);
    }
    bool init() {
        gles = dlopen((folder + "/libGLESv2.dylib").c_str(), RTLD_NOW | RTLD_GLOBAL);
        egl = dlopen((folder + "/libEGL.dylib").c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!egl || !gles)
            return false;
        auto get = API(eglGetProcAddress)("eglGetPlatformDisplayEXT");
        if (!get)
            return false;
        EGLint attrs[] = {0x3203, 0x3489, EGL_NONE};
        display = ((EGLDisplay(*)(EGLenum, void *, EGLint *))get)(0x3202, nullptr, attrs);
        if (!display || !API(eglInitialize)(display, nullptr, nullptr))
            return false;
        EGLint options[] = {EGL_SURFACE_TYPE,
                            EGL_PBUFFER_BIT,
                            EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES2_BIT | 0x40,
                            EGL_RED_SIZE,
                            8,
                            EGL_GREEN_SIZE,
                            8,
                            EGL_BLUE_SIZE,
                            8,
                            EGL_ALPHA_SIZE,
                            8,
                            EGL_DEPTH_SIZE,
                            16,
                            EGL_STENCIL_SIZE,
                            8,
                            EGL_NONE};
        EGLint count = 0;
        return API(eglChooseConfig)(display, options, &config, 1, &count) && count;
    }
    bool resize(uint32_t width, uint32_t height) {
        if (!width || !height || width > 4096 || height > 4096 || width * height > MAX_GL / 4)
            return false;
        EGLint options[] = {EGL_WIDTH, (int)width, EGL_HEIGHT, (int)height, EGL_NONE};
        auto next = API(eglCreatePbufferSurface)(display, config, options);
        if (!next || !API(eglMakeCurrent)(display, next, next, context))
            return false;
        if (surface)
            API(eglDestroySurface)(display, surface);
        surface = next;
        history.clear();
        w = width;
        h = height;
        return true;
    }
    void reset() {
        report(true);
        draws = lastReport = 0;
        if (context) {
            API(eglMakeCurrent)(display, nullptr, nullptr, nullptr);
            API(eglDestroyContext)(display, context);
            if (surface)
                API(eglDestroySurface)(display, surface);
        }
        if (frames)
            fprintf(stderr, "AOS_GL swaps=%u lane=%s\n", frames, channel);
        if (rawBytes)
            fprintf(stderr, "AOS_PRESENT lane=%s frames=%u packed=%u raw=%llu wire=%llu partial=%u identical=%u\n",
                    channel, frames, encoded, (unsigned long long)rawBytes, (unsigned long long)wireBytes,
                    partial, duplicates);
        rawBytes = wireBytes = encoded = partial = duplicates = 0;
        // 使用者切換或視窗關閉後釋放先前的大型紋理與回傳緩衝區。
        releaseBuffers();
        surface = nullptr;
        context = nullptr;
        frames = 0;
        pack = unpack = {};
        fences.clear();
    }
    ~Driver() {
        reset();
        if (display)
            API(eglTerminate)(display);
    }
    bool bound(GLenum what) {
        GLint id = 0;
        API(glGetIntegerv)(what, &id);
        return id != 0;
    }
    size_t uniformBytes(GLuint program, GLint loc) {
        GLint n = 0;
        API(glGetProgramiv)(program, GL_ACTIVE_UNIFORMS, &n);
        for (int i = 0; i < n; i++) {
            char name[1024] = {};
            GLsizei len = 0;
            GLint size = 0;
            GLenum type = 0;
            API(glGetActiveUniform)(program, i, sizeof name, &len, &size, &type, name);
            auto first = API(glGetUniformLocation)(program, name);
            if (first < 0 || loc < first || loc - first >= size)
                continue;
            switch (type) {
            case GL_UNSIGNED_INT_VEC2:
            case GL_INT_VEC2:
            case GL_FLOAT_VEC2:
            case GL_BOOL_VEC2:
                return 8;
            case GL_UNSIGNED_INT_VEC3:
            case GL_INT_VEC3:
            case GL_FLOAT_VEC3:
            case GL_BOOL_VEC3:
                return 12;
            case GL_UNSIGNED_INT_VEC4:
            case GL_INT_VEC4:
            case GL_FLOAT_VEC4:
            case GL_BOOL_VEC4:
            case GL_FLOAT_MAT2:
                return 16;
            case GL_FLOAT_MAT2x3:
            case GL_FLOAT_MAT3x2:
                return 24;
            case GL_FLOAT_MAT2x4:
            case GL_FLOAT_MAT4x2:
                return 32;
            case GL_FLOAT_MAT3x4:
            case GL_FLOAT_MAT4x3:
                return 48;
            case GL_FLOAT_MAT3:
                return 36;
            case GL_FLOAT_MAT4:
                return 64;
            default:
                return 4;
            }
        }
        return 4;
    }
    bool peerClosed = false;
    bool execute(Request q) {
        bool respond = true;
        Reply reply = {};
        const uint8_t *frame = nullptr;
        result.clear();
        // 裝置持有者非正常離開後，新的工作階段只能從清空狀態開始。
        if (q.op != OPEN && (!context || q.stream != stream))
            return false;
        switch (q.op) {
        case OPEN: {
            reset();
            stream = q.stream;
            pid = q.args[3];
            uid = q.args[4];
            if (!display && !init())
                return false;
            const char *ext = API(eglQueryString)(display, EGL_EXTENSIONS);
            bool robust = ext && strstr(ext, "EGL_ANGLE_robust_resource_initialization");
            if (q.args[2] != 2 && q.args[2] != 3)
                return false;
            es3 = q.args[2] == 3;
            EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, es3 ? 3 : 2, robust ? 0x3453 : EGL_NONE, EGL_TRUE,
                              EGL_NONE};
            context = API(eglCreateContext)(display, config, nullptr, attrs);
            if (!context || !resize(q.args[0], q.args[1]))
                return false;
            if (es3) {
                GLint major = 0;
                API(glGetIntegerv)(GL_MAJOR_VERSION, &major);
                if (major < 3)
                    return false;
                fprintf(stderr, "AOS_GL native=%s lane=%s\n", API(glGetString)(GL_VERSION), channel);
            }
            auto renderer = (const char *)API(glGetString)(GL_RENDERER);
            if (!renderer || !strstr(renderer, "Metal"))
                return false;
            fprintf(stderr, "AOS_GL renderer=%s size=%ux%u lane=%s es=%u pid=%u uid=%u\n", renderer, w, h,
                    channel, q.args[2], q.args[3], q.args[4]);
            result.assign(renderer, renderer + strlen(renderer) + 1);
            reply.value = 1;
            break;
        }
        case RESIZE:
            reply.value = resize(q.args[0], q.args[1]);
            break;
        case PRESENT: {
            size_t bytes = size_t(w) * h * 4;
            auto pixels = frameBuffer(bytes);
            if (!pixels)
                return false;
            GLint fb = 0, pbo = 0, read = 0;
            GLenum target = es3 ? GL_READ_FRAMEBUFFER : GL_FRAMEBUFFER;
            API(glGetIntegerv)(es3 ? GL_READ_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &fb);
            if (fb)
                API(glBindFramebuffer)(target, 0);
            if (es3) {
                API(glGetIntegerv)(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);
                if (pbo)
                    API(glBindBuffer)(GL_PIXEL_PACK_BUFFER, 0);
                API(glGetIntegerv)(GL_READ_BUFFER, &read);
                API(glReadBuffer)(GL_BACK);
                for (auto name : {GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS})
                    API(glPixelStorei)(name, 0);
            }
            API(glPixelStorei)(GL_PACK_ALIGNMENT, 4);
            API(glReadPixels)(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            API(glPixelStorei)(GL_PACK_ALIGNMENT, pack.alignment);
            if (es3) {
                API(glPixelStorei)(GL_PACK_ROW_LENGTH, pack.rowLength);
                API(glPixelStorei)(GL_PACK_SKIP_ROWS, pack.skipRows);
                API(glPixelStorei)(GL_PACK_SKIP_PIXELS, pack.skipPixels);
                API(glReadBuffer)(read);
                if (pbo)
                    API(glBindBuffer)(GL_PIXEL_PACK_BUFFER, pbo);
            }
            if (fb)
                API(glBindFramebuffer)(target, fb);
            if (!frames++)
                fprintf(stderr, "AOS_GL first_swap=1 lane=%s size=%ux%u\n", channel, w, h);
            reply.value = 1;
            // 僅保留一個前景 3D 通道的前幀，不在系統 UI 的各個通道重複配置。
            bool delta = !strncmp(channel, "gles", 4) && q.args[1] == aos_present::ROWS &&
                         bytes <= aos_present::MAX_HISTORY;
            aos_present::Rows rows{0, h};
            if (delta) {
                if (q.args[2] && history.size() == bytes)
                    rows = aos_present::changed(history.data(), pixels, w, h);
                if (rows.count) {
                    size_t offset = size_t(rows.first)*w*4;
                    history.resize(bytes);
                    memcpy(history.data()+offset, pixels+offset, size_t(rows.count)*w*4);
                }
            } else {
                history.clear();
            }
            if (rows.count < h) {
                frame = pixels + size_t(rows.first)*w*4;
                reply.bytes = rows.count*w*4;
                reply.value = aos_present::ROWS | rows.first;
                if (rows.count) ++partial;
                else ++duplicates;
            } else if (q.args[0] == aos_present::RLE && aos_present::encode(pixels, bytes, input)) {
                frame = input.data();
                reply.bytes = (uint32_t)input.size();
                reply.value = aos_present::RLE;
                ++encoded;
            } else {
                frame = pixels;
                reply.bytes = (uint32_t)bytes;
            }
            rawBytes += bytes;
            wireBytes += reply.bytes;
            report(false);
            break;
        }
        case CLOSE:
            reset();
            break;
#include "host.inc"
        default:
            return false;
        }
        if (!respond)
            return true;
        if (!frame) {
            reply.bytes = (uint32_t)result.size();
            frame = result.data();
        }
        if (sendAll(0, &reply, sizeof reply) && sendAll(0, frame, reply.bytes))
            return true;
        // QEMU 結束時匿名通訊端進入 EOF。逾時或通道仍在運作時照常回報失敗。
        char byte;
        peerClosed = recv(0, &byte, 1, MSG_PEEK | MSG_DONTWAIT) == 0;
        if (!peerClosed)
            fprintf(stderr, "AOS_GL send_failed=%u lane=%s bytes=%u\n", q.op, channel, reply.bytes);
        return false;
    }
    int run() {
        Request q;
        aos_gl::CommandStream commands;
        // 閒置時只釋放已傳完的暫存資料，保留 GL 狀態與紋理。
        // 只在有大型緩衝區時設定一次逾時，回收後恢復阻塞，不定期喚醒閒置程序。
        bool timed = false;
        for (;;) {
            size_t retained = mapped + input.capacity() + result.capacity() + history.capacity();
            bool large = retained >= 1024 * 1024;
            if (large != timed) {
                timeval timeout = {large ? 5 : 0, 0};
                if (!setsockopt(0, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout))
                    timed = large;
            }
            ssize_t n = commands.next(0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && timed && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                releaseBuffers();
                fprintf(stderr, "AOS_GL idle_bytes=%zu lane=%s\n", retained, channel);
                continue;
            }
            if (n <= 0 || !commands.take(0, &q, sizeof q))
                break;
            if (q.magic != GL_V1 || q.bytes > MAX_GL)
                return 1;
            input.resize(q.bytes);
            if (!commands.take(0, input.data(), q.bytes) || !execute(q)) {
                if (peerClosed) {
                    fprintf(stderr, "AOS_GL peer_closed=1 lane=%s op=%u\n", channel, q.op);
                    return 0;
                }
                fprintf(stderr, "AOS_GL rejected=%u lane=%s bytes=%u a=%x,%x,%x,%x,%x,%x,%x,%x\n", q.op,
                        channel, q.bytes, q.args[0], q.args[1], q.args[2], q.args[3], q.args[4], q.args[5],
                        q.args[6], q.args[7]);
                return 1;
            }
        }
        return 0;
    }
};

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc != 3 || argv[1][0] != '/')
        return 2;
    channel = argv[2];
    folder = argv[1];
    Driver driver;
    return driver.run();
}
