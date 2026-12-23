// 既有 EGL 負責 Android 視窗與未支援的 context，GLES 2 和 3.0 的命令交給 Metal。
#include "gl.h"
#include "command_stream.h"
#include "client_indices.h"
#include "present.h"
#include <android/log.h>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <unordered_set>
#include <unordered_map>
#include <algorithm>
#include <memory>
#include <initializer_list>

static void *address(const char *name) {
#ifdef AOS_MESA
    static void *e = dlopen("/vendor/lib64/egl/libEGL_mesa.so", RTLD_LOCAL | RTLD_NOW);
    static void *g = dlopen("/vendor/lib64/egl/libGLESv2_mesa.so", RTLD_LOCAL | RTLD_NOW);
    auto p = dlsym(name[0] == 'e' ? e : g, name);
    if (!p && e) {
        auto get = (decltype(&eglGetProcAddress))dlsym(e, "eglGetProcAddress");
        if (get)
            p = (void *)get(name);
    }
    return p;
#else
    static void *e = dlopen("/vendor/lib64/egl/libEGL_angle.so", RTLD_LOCAL | RTLD_NOW);
    static void *g = dlopen("/vendor/lib64/egl/libGLESv2_angle.so", RTLD_LOCAL | RTLD_NOW);
    return dlsym(name[0] == 'e' ? e : g, name);
#endif
}
template <class F> static F local(const char *name) { return (F)address(name); }
#define SW(name) ([] { static auto fn = local<decltype(&name)>(#name); return fn; }())

struct Array {
    const void *ptr;
    GLint size;
    GLenum type;
    GLboolean normalized;
    GLsizei stride;
    GLuint buffer;
};
struct Context {
    int fd = -1;
    PixelLayout pack, unpack;
    GLuint packBuffer = 0, unpackBuffer = 0;
    struct Map {
        GLintptr offset;
        GLbitfield access;
        std::vector<uint8_t> data;
    };
    std::unordered_map<GLuint, Map> maps;
    aos_gl::ClientIndices indexData;
    GLuint binding(GLenum target) {
        GLint id = 0;
        if (auto name = bindingFor(target))
            glGetIntegerv(name, &id);
        return id;
    }
    void forget(GLuint id) {
        maps.erase(id);
        indexData.forget(id);
        for (auto &item : staging)
            if (item == id)
                item = 0;
        if (indexStage == id)
            indexStage = 0;
        for (auto slot : {&arrayBuffer, &elementBuffer, &packBuffer, &unpackBuffer})
            if (*slot == id)
                *slot = 0;
    }
    void *map(unsigned op, GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
        GLuint id = binding(target);
        if (!id || maps.count(id) || offset < 0 || length <= 0 || length > MAX_GL ||
            offset > INT32_MAX - length) {
            error = GL_INVALID_OPERATION;
            return nullptr;
        }
        auto &m = maps[id];
        m.offset = offset;
        m.access = access;
        m.data.resize(length);
        if (!call(op, {target, uint32_t(offset), uint32_t(length), access}, nullptr, 0, m.data.data(),
                  length)) {
            maps.erase(id);
            return nullptr;
        }
        return m.data.data();
    }
    void pointer(GLenum target, GLenum pname, void **out) {
        if (!out || pname != GL_BUFFER_MAP_POINTER) {
            error = GL_INVALID_ENUM;
            return;
        }
        auto it = maps.find(binding(target));
        *out = it == maps.end() ? nullptr : it->second.data.data();
    }
    void writeMap(GLenum target, GLintptr offset, GLsizeiptr length) {
        auto it = maps.find(binding(target));
        if (it == maps.end() || !(it->second.access & GL_MAP_FLUSH_EXPLICIT_BIT)) {
            error = GL_INVALID_OPERATION;
            return;
        }
        auto &m = it->second;
        if (offset < 0 || length < 0 || size_t(offset) > m.data.size() ||
            size_t(length) > m.data.size() - offset) {
            error = GL_INVALID_VALUE;
            return;
        }
        glBufferSubData(target, m.offset + offset, length, m.data.data() + offset);
    }
    GLboolean unmap(GLenum target) {
        auto it = maps.find(binding(target));
        if (it == maps.end()) {
            error = GL_INVALID_OPERATION;
            return GL_FALSE;
        }
        auto &m = it->second;
        if ((m.access & (GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT)) == GL_MAP_WRITE_BIT)
            glBufferSubData(target, m.offset, m.data.size(), m.data.data());
        maps.erase(it);
        return fd >= 0;
    }
    const GLubyte *extension(GLenum name, GLuint index) {
        static const char *ext[] = {"GL_OES_rgb8_rgba8", "GL_OES_packed_depth_stencil",
                                    "GL_OES_element_index_uint", "GL_OES_texture_npot"};
        if (name != GL_EXTENSIONS || index >= 4) {
            error = name != GL_EXTENSIONS ? GL_INVALID_ENUM : GL_INVALID_VALUE;
            return nullptr;
        }
        return (const GLubyte *)ext[index];
    }
    uint64_t stream = 0;
    EGLContext ctx;
    bool ui = false;
    unsigned version = 2;
    unsigned w = 0, h = 0;
    unsigned textureWidth = 0, textureHeight = 0;
    aos_present::Rows rows;
    bool hasFrame = false;
    GLuint arrayBuffer = 0, elementBuffer = 0, program = 0, texture = 0;
    GLenum error = 0;
    char renderer[512] = {};
    std::vector<uint8_t> pixels, pending;
    GLuint staging[16] = {};
    GLuint indexStage = 0;
    Array arrays[16] = {};
    bool enabled[16] = {};
    void fail() {
        if (fd >= 0)
            close(fd);
        fd = -1;
        error = GL_OUT_OF_MEMORY;
    }
    bool flush() {
        if (fd < 0 || !aos_gl::sendReady(fd, pending.data(), pending.size())) {
            fail();
            return false;
        }
        pending.clear();
        return true;
    }
    uint32_t call(unsigned op, std::initializer_list<uint32_t> values, const void *in = nullptr,
                  size_t n = 0, void *out = nullptr, size_t cap = 0, bool sync = true) {
        if (fd < 0 || n > MAX_GL || cap > MAX_GL || (n && !in) || (cap && !out)) {
            error = GL_INVALID_VALUE;
            return 0;
        }
        Request q = {stream, GL_V1, op, (uint32_t)n, {}, 0};
        std::copy(values.begin(), values.end(), q.args);
        auto p = (const uint8_t *)&q;
        pending.insert(pending.end(), p, p + sizeof q);
        if (n > 4096) {
            if (!flush() || !aos_gl::sendReady(fd, in, n)) {
                fail();
                return 0;
            }
        } else if (n) {
            p = (const uint8_t *)in;
            pending.insert(pending.end(), p, p + n);
        }
        if (!sync && pending.size() < 16384)
            return 0;
        if (!flush() || !sync)
            return 0;
        Reply r;
        if (!aos_gl::recvReady(fd, &r, sizeof r) || r.bytes > cap) {
            fail();
            return 0;
        }
        if (op == PRESENT && (r.value & ~aos_present::ROW_MASK) == aos_present::ROWS) {
            if (!hasFrame || ui || cap != size_t(w)*h*4 || !rows.parse(r.value, r.bytes, w, h) ||
                (r.bytes && !aos_gl::recvReady(fd, (uint8_t *)out + size_t(rows.first)*w*4, r.bytes))) {
                fail();
                return 0;
            }
            return 1;
        }
        if (op == PRESENT && r.value == aos_present::RLE) {
            // flush 已清空 pending，解碼完成後不得把回覆當成指令送回主機。
            if (r.bytes > aos_present::MAX_ENCODED || r.bytes >= cap) {
                fail();
                return 0;
            }
            pending.resize(r.bytes);
            bool ok = aos_gl::recvReady(fd, pending.data(), r.bytes) &&
                      aos_present::decode(pending.data(), r.bytes, (uint8_t *)out, cap);
            pending.clear();
            if (!ok)
                fail();
            return ok;
        }
        if ((op == PRESENT && (r.value != 1 || r.bytes != cap)) || !aos_gl::recvReady(fd, out, r.bytes)) {
            fail();
            return 0;
        }
        return r.value;
    }
    ~Context() {
        if (fd >= 0) {
            call(CLOSE, {});
            fail();
        }
    }
    const GLubyte *string(GLenum what) {
        const char *s = nullptr;
        switch (what) {
        case GL_RENDERER:
            s = renderer;
            break;
        case GL_VERSION:
            s = version == 3 ? "OpenGL ES 3.0 AgenticOS" : "OpenGL ES 2.0 AgenticOS";
            break;
        case GL_SHADING_LANGUAGE_VERSION:
            s = version == 3 ? "OpenGL ES GLSL ES 3.00" : "OpenGL ES GLSL ES 1.00";
            break;
        case GL_VENDOR:
            s = "AgenticOS";
            break;
        case GL_EXTENSIONS:
            s = "GL_OES_rgb8_rgba8 GL_OES_packed_depth_stencil GL_OES_element_index_uint "
                "GL_OES_texture_npot";
            break;
        default:
            error = GL_INVALID_ENUM;
        }
        return (const GLubyte *)s;
    }
    bool prepare(int count);
    void indices(GLenum mode, GLsizei count, GLenum type, const void *indices);
    bool present();
    static size_t indexWidth(GLenum type) {
        return type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : type == GL_UNSIGNED_INT ? 4 : 0;
    }
    bool prepareElements(GLsizei count, GLenum type, uintptr_t offset) {
        // 只有 ES 2 維護客體端的索引副本。ES 3 的頂點狀態由目前的 VAO 決定。
        if (version != 2 || !count || elementBuffer == indexStage)
            return true;
        for (int i=0; i<16; ++i) {
            if (!enabled[i] || arrays[i].buffer)
                continue;
            int n = indexData.vertices(elementBuffer, offset, count, indexWidth(type));
            return n > 0 && prepare(n);
        }
        return true;
    }
};
static std::mutex lock;
static std::unordered_map<EGLContext, std::shared_ptr<Context>> slots;
static thread_local std::shared_ptr<Context> active;
static void invalid() { active->error = GL_INVALID_VALUE; }
#include "guest.inc"
#ifdef AOS_MESA
#include "egl.inc"
#endif

bool Context::prepare(int count) {
    if (count < 0)
        return false;
    if (!count)
        return true;
    for (int i = 0; i < 16; i++) {
        auto a = arrays[i];
        if (!enabled[i] || a.buffer)
            continue;
        if (!a.ptr || a.stride < 0 || a.size < 1 || a.size > 4)
            return false;
        size_t scalar = a.type == GL_BYTE || a.type == GL_UNSIGNED_BYTE     ? 1
                        : a.type == GL_SHORT || a.type == GL_UNSIGNED_SHORT ? 2
                                                                            : 4;
        size_t width = scalar * a.size;
        size_t n = width + size_t(count - 1) * (a.stride ? a.stride : width);
        if (n > MAX_GL)
            return false;
        GLuint &tmp = staging[i];
        GLuint saved = arrayBuffer;
        if (!tmp)
            glGenBuffers(1, &tmp);
        if (!tmp)
            return false;
        glBindBuffer(GL_ARRAY_BUFFER, tmp);
        glBufferData(GL_ARRAY_BUFFER, n, a.ptr, GL_STREAM_DRAW);
        glVertexAttribPointer(i, a.size, a.type, a.normalized, a.stride, (const void *)0);
        glBindBuffer(GL_ARRAY_BUFFER, saved);
        arrays[i] = a;
        // 保留物件名稱，下一次用 glBufferData 換資料，避免每次繪製都同步建立新物件。
    }
    return true;
}
void Context::indices(GLenum mode, GLsizei count, GLenum type, const void *data) {
    if (count == 0)
        return;
    size_t width = indexWidth(type);
    if (count < 0 || !width || size_t(count) > MAX_GL / width || !data)
        return invalid();
    if (!prepare(aos_gl::vertexCount(data, count, width)))
        return invalid();
    if (!indexStage)
        glGenBuffers(1, &indexStage);
    if (!indexStage)
        return invalid();
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexStage);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, count * width, data, GL_STREAM_DRAW);
    glDrawElements(mode, count, type, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

bool Context::present() {
    pixels.resize(w * h * 4);
    rows = {0, h};
    if (!call(PRESENT, {aos_present::RLE, ui ? 0u : aos_present::ROWS, unsigned(hasFrame)},
              nullptr, 0, pixels.data(), pixels.size()))
        return false;
    hasFrame = false;
    // 本機 EGL 只上傳最後一張紋理，Android 仍擁有視窗、方向與交換鏈。
    if (!program) {
        program = SW(glCreateProgram)();
        auto add = [&](GLenum type, const char *src) {
            GLuint shader = SW(glCreateShader)(type);
            SW(glShaderSource)(shader, 1, &src, nullptr);
            SW(glCompileShader)(shader);
            SW(glAttachShader)(program, shader);
            SW(glDeleteShader)(shader);
        };
        add(GL_VERTEX_SHADER,
            "attribute vec2 xy;varying vec2 uv;void main(){gl_Position=vec4(xy,0.,1.);uv=xy*.5+.5;}");
        add(GL_FRAGMENT_SHADER, "precision mediump float;uniform sampler2D s;varying vec2 uv;void "
                                "main(){gl_FragColor=texture2D(s,uv);}");
        SW(glBindAttribLocation)(program, 0, "xy");
        SW(glLinkProgram)(program);
        SW(glUseProgram)(program);
        SW(glGenTextures)(1, &texture);
        SW(glBindTexture)(GL_TEXTURE_2D, texture);
        SW(glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        SW(glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        static const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
        GLuint vbo = 0;
        SW(glGenBuffers)(1, &vbo);
        SW(glBindBuffer)(GL_ARRAY_BUFFER, vbo);
        SW(glBufferData)(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
        SW(glVertexAttribPointer)(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        SW(glEnableVertexAttribArray)(0);
    }
    SW(glViewport)(0, 0, w, h);
    if (textureWidth != w || textureHeight != h) {
        SW(glTexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        if (SW(glGetError)() != GL_NO_ERROR)
            return false;
        textureWidth = w;
        textureHeight = h;
    } else if (rows.count) {
        SW(glTexSubImage2D)(GL_TEXTURE_2D, 0, 0, rows.first, w, rows.count, GL_RGBA, GL_UNSIGNED_BYTE,
                            pixels.data() + size_t(rows.first)*w*4);
    }
    SW(glDrawArrays)(GL_TRIANGLE_STRIP, 0, 4);
    hasFrame = SW(glGetError)() == GL_NO_ERROR;
    return hasFrame;
}

static std::unordered_set<EGLSurface> offscreen;
extern "C" EGLSurface eglCreatePbufferSurface(EGLDisplay d, EGLConfig config, const EGLint *attrs) {
    auto surface = SW(eglCreatePbufferSurface)(d, config, attrs);
    if (surface) {
        std::lock_guard<std::mutex> guard(lock);
        offscreen.insert(surface);
    }
    return surface;
}
extern "C" EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface s) {
    if (!SW(eglDestroySurface)(d, s))
        return EGL_FALSE;
    std::lock_guard<std::mutex> guard(lock);
    offscreen.erase(s);
    return EGL_TRUE;
}
extern "C" EGLBoolean eglMakeCurrent(EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    if (active)
        active->flush();
    if (!SW(eglMakeCurrent)(display, draw, read, ctx))
        return EGL_FALSE;
    active.reset();
    if (!ctx || draw != read)
        return EGL_TRUE;
    std::lock_guard<std::mutex> guard(lock);
    auto it = slots.find(ctx);
    if (it == slots.end())
        return EGL_TRUE;
    auto slot = it->second;
    if (!slot->ui && slot->fd < 0 && (!draw || offscreen.count(draw))) {
        slots.erase(it);
        return EGL_TRUE;
    }
    EGLint w = 1, h = 1;
    if (draw) {
        SW(eglQuerySurface)(display, draw, EGL_WIDTH, &w);
        SW(eglQuerySurface)(display, draw, EGL_HEIGHT, &h);
    }
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || w * h > MAX_GL / 4)
        return EGL_TRUE;
    auto &c = *slot;
    if (c.fd < 0) {
        arc4random_buf(&c.stream, sizeof c.stream);
        if (c.ui) {
            for (int index = 0; index < 6 && c.fd < 0; index++) {
                char dev[32];
                snprintf(dev, sizeof dev, "/dev/aos-ui%d", index);
                c.fd = open(dev, O_RDWR | O_CLOEXEC | O_NONBLOCK);
            }
        } else {
            // virtio-serial 的每個埠同時只允許一個持有者。先用主埠，舊映像可照常運作。
            for (auto port : {"/dev/aos-gles", "/dev/aos-gles1", "/dev/aos-gles2"}) {
                c.fd = open(port, O_RDWR | O_CLOEXEC | O_NONBLOCK);
                if (c.fd >= 0) break;
            }
        }
        if (c.fd < 0 ||
            !c.call(OPEN, {(unsigned)w, (unsigned)h, c.version, (unsigned)getpid(), (unsigned)getuid()},
                    nullptr, 0, c.renderer, sizeof c.renderer - 1)) {
            slots.erase(it);
            return EGL_TRUE;
        }
        __android_log_print(ANDROID_LOG_INFO, "AOSGL", "%s %dx%d", c.renderer, w, h);
    } else if ((c.w != w || c.h != h) && !c.call(RESIZE, {(unsigned)w, (unsigned)h}))
        return EGL_FALSE;
    if (c.w != w || c.h != h) c.hasFrame = false;
    c.w = w;
    c.h = h;
    active = slot;
    return EGL_TRUE;
}
static thread_local EGLint contextError = EGL_SUCCESS;
extern "C" EGLint eglGetError() {
    EGLint driver = SW(eglGetError)();
    EGLint saved = contextError;
    contextError = EGL_SUCCESS;
    return driver != EGL_SUCCESS ? driver : saved;
}
extern "C" EGLContext eglCreateContext(EGLDisplay display, EGLConfig config, EGLContext share,
                                       const EGLint *attrs) {
    int version = 1, minor = 0;
    for (auto p = attrs; p && *p != EGL_NONE; p += 2)
        if (p[0] == EGL_CONTEXT_CLIENT_VERSION)
            version = p[1];
        else if (p[0] == 0x30fb)
            minor = p[1];
#ifdef AOS_MESA
    // 軟體顯示驅動可接受 3.2，但跨機繪圖目前只提供到 3.0。
    // 讓引擎依序要求可用版本，避免誤選由 CPU 處理的高版本。
    if (version == 3 && minor > 0 && getuid()%100000 >= 10000) {
        SW(eglGetError)();
        contextError = EGL_BAD_MATCH;
        return EGL_NO_CONTEXT;
    }
#endif
    EGLContext ctx = SW(eglCreateContext)(display, config, share, attrs);
    if (ctx && !share && attrs && getuid() % 100000 >= 1000) {
        char thread[16] = {};
        bool ui = pthread_getname_np(pthread_self(), thread, sizeof thread) == 0 &&
                  !strcmp(thread, "RenderThread");
        if (!ui && getuid() % 100000 < 10000)
            return ctx;
        if (version == 2 || (version == 3 && minor == 0)) {
            std::lock_guard<std::mutex> guard(lock);
            auto c = std::make_shared<Context>();
            c->ctx = ctx;
            c->ui = ui;
            c->version = version;
            slots[ctx] = c;
        }
    }
    return ctx;
}
extern "C" EGLBoolean eglDestroyContext(EGLDisplay d, EGLContext ctx) {
    if (!SW(eglDestroyContext)(d, ctx))
        return EGL_FALSE;
    std::lock_guard<std::mutex> guard(lock);
    slots.erase(ctx);
    return EGL_TRUE;
}
extern "C" EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s) {
    if (active && !active->present())
        return EGL_FALSE;
    return SW(eglSwapBuffers)(d, s);
}
extern "C" EGLBoolean eglSwapBuffersWithDamageKHR(EGLDisplay d, EGLSurface s, const EGLint *rects,
                                                  EGLint count) {
    if (active)
        return eglSwapBuffers(d, s);
    auto damage = SW(eglSwapBuffersWithDamageKHR);
    return damage ? damage(d, s, rects, count) : SW(eglSwapBuffers)(d, s);
}
static void *lookup(const char *symbol) {
#define HOOK(fn)                                                                                           \
    if (!strcmp(symbol, #fn))                                                                              \
        return (void *)fn;
    HOOK(eglCreatePbufferSurface)
    HOOK(eglGetError)
    HOOK(eglDestroySurface)
    HOOK(eglMakeCurrent) HOOK(eglCreateContext) HOOK(eglDestroyContext) HOOK(eglSwapBuffers)
        HOOK(eglSwapBuffersWithDamageKHR)
#include "lookup.inc"
            return nullptr;
}
extern "C" __eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *symbol) {
    if (auto p = lookup(symbol))
        return (__eglMustCastToProperFunctionPointerType)p;
    return SW(eglGetProcAddress)(symbol);
}
