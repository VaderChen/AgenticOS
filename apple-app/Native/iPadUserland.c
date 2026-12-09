#include "DesktopBridge.h"
#include <TargetConditionals.h>

#if TARGET_OS_IOS && !TARGET_OS_SIMULATOR
#include <Python/Python.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// 由原生 Metal 合成器提供 Python 可呼叫的圖形工作程序。
PyObject *aos_ipad_graphics(int log);
void aos_ipad_graphics_report(PyObject *graphics);

struct AOSiPadFrames {
    pthread_mutex_t lock;
    void *slots[3];
    bool rendering[3];
    bool initialized[3];
    unsigned width, height;
    size_t row_bytes, pitch;
    unsigned latest;
    uint64_t sequence;
    uint64_t last_presented;
    uint64_t presentations;
    uint64_t copied_bytes;
    int wire;
    int pacing_log;
};

AOSiPadFrames *aos_ipad_frames_create(void *first, void *second, void *third,
                                     unsigned width, unsigned height, size_t pitch) {
    if (!first || !second || !third || !width || !height ||
        width > AOS_PANEL_MAX_EDGE || height > AOS_PANEL_MAX_EDGE ||
        (uint64_t)width * height > AOS_PANEL_MAX_PIXELS || pitch < width * sizeof(uint32_t)) return NULL;
    AOSiPadFrames *frames = calloc(1, sizeof *frames);
    if (!frames) return NULL;
    if (pthread_mutex_init(&frames->lock, NULL)) {
        free(frames);
        return NULL;
    }
    frames->slots[0] = first;
    frames->slots[1] = second;
    frames->slots[2] = third;
    frames->width = width;
    frames->height = height;
    frames->row_bytes = width * sizeof(uint32_t);
    frames->pitch = pitch;
    frames->wire = -1;
    frames->pacing_log = -1;
    return frames;
}

void aos_ipad_frames_destroy(AOSiPadFrames *frames) {
    pthread_mutex_destroy(&frames->lock);
    free(frames);
}

int aos_ipad_frame_acquire(AOSiPadFrames *frames, uint64_t after, uint64_t *sequence) {
    pthread_mutex_lock(&frames->lock);
    int slot = -1;
    if (frames->sequence > after && !frames->rendering[frames->latest]) {
        slot = (int)frames->latest;
        frames->rendering[slot] = true;
        *sequence = frames->sequence;
    }
    pthread_mutex_unlock(&frames->lock);
    return slot;
}

void aos_ipad_frame_release(AOSiPadFrames *frames, int slot) {
    pthread_mutex_lock(&frames->lock);
    frames->rendering[slot] = false;
    pthread_mutex_unlock(&frames->lock);
}

void aos_ipad_frame_presented(AOSiPadFrames *frames, uint64_t sequence, double time) {
    if (time <= 0) return;
    pthread_mutex_lock(&frames->lock);
    if (sequence > frames->last_presented) {
        frames->last_presented = sequence;
        frames->presentations++;
        if (frames->pacing_log >= 0)
            dprintf(frames->pacing_log, "ipad_drawable_presented sequence=%llu at_s=%.6f\n", (unsigned long long)sequence, time);
    }
    pthread_mutex_unlock(&frames->lock);
}

// Linux 的像素列緊密排列，Metal 的列尾可能有對齊填充。
static size_t sync_frame_pixels(AOSiPadFrames *frames, unsigned slot, const uint8_t *source) {
    const size_t row_bytes = frames->row_bytes;
    uint8_t *target = frames->slots[slot];
    size_t copied = 0;
    for (unsigned row = 0; row < frames->height; ++row) {
        uint8_t *dst = target + row * frames->pitch;
        const uint8_t *src = source + row * row_bytes;
        if (!frames->initialized[slot]) {
            memcpy(dst, src, row_bytes);
            copied += row_bytes;
        } else if (memcmp(dst, src, row_bytes) != 0) {
            const size_t block = 512;
            for (size_t offset = 0; offset < row_bytes; offset += block) {
                size_t remaining = row_bytes - offset;
                size_t length = remaining < block ? remaining : block;
                if (memcmp(dst + offset, src + offset, length) == 0) continue;
                memcpy(dst + offset, src + offset, length);
                copied += length;
            }
        }
    }
    return copied;
}

static bool update_frame(AOSiPadFrames *frames, const uint8_t *source) {
    // 呼叫端持鎖。Metal 已用完的最新畫格可以直接更新。
    const unsigned latest = frames->latest;
    unsigned slot = latest;
    if (frames->rendering[latest]) {
        for (slot = 0; slot < 3 && frames->rendering[slot]; ++slot) {}
        if (slot == 3) return false;
        const uint8_t *current = frames->slots[latest];
        unsigned row = 0;
        while (row < frames->height &&
               memcmp(current + row * frames->pitch, source + row * frames->row_bytes, frames->row_bytes) == 0)
            ++row;
        if (row == frames->height) return false;
    }
    const size_t copied = sync_frame_pixels(frames, slot, source);
    // 輪替時，舊緩衝區可能恰好與新畫面相同，仍須發布新的序號。
    if (!copied && slot == latest) return false;
    frames->copied_bytes += copied;
    frames->initialized[slot] = true;
    frames->latest = slot;
    frames->sequence++;
    return true;
}

static PyObject *publish_frame(PyObject *capsule, PyObject *address) {
    AOSiPadFrames *frames = PyCapsule_GetPointer(capsule, "AgenticOS.Frames");
    const void *pixels = PyLong_AsVoidPtr(address);
    if (!frames || PyErr_Occurred()) return NULL;
    pthread_mutex_lock(&frames->lock);
    bool published = update_frame(frames, pixels);
    pthread_mutex_unlock(&frames->lock);
    if (published) {
        static const uint8_t update[] = {0xa5, 0x5a, 0xff, 0, 0};
        (void)write(frames->wire, update, sizeof update);
    }
    Py_RETURN_NONE;
}

static PyMethodDef frame_callback = {"publish_frame", publish_frame, METH_O, NULL};

static pthread_mutex_t python_lock = PTHREAD_MUTEX_INITIALIZER;
static bool python_ready;

static int initialize_python(const char *home, const char *modules, const char *engine) {
    pthread_mutex_lock(&python_lock);
    if (python_ready) {
        pthread_mutex_unlock(&python_lock);
        return 0;
    }
    setenv("LIBUNICORN_PATH", engine, 1);
    PyPreConfig pre;
    PyPreConfig_InitIsolatedConfig(&pre);
    pre.utf8_mode = 1;
    PyStatus status = Py_PreInitialize(&pre);
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.write_bytecode = 0;
    config.install_signal_handlers = 0;
    config.buffered_stdio = 0;
    if (!PyStatus_Exception(status)) status = PyConfig_SetBytesString(&config, &config.home, home);
    if (!PyStatus_Exception(status)) status = Py_InitializeFromConfig(&config);
    PyConfig_Clear(&config);
    if (PyStatus_Exception(status)) {
        fprintf(stderr, "Python 啟動失敗：%s\n", status.err_msg ? status.err_msg : "未知錯誤");
        pthread_mutex_unlock(&python_lock);
        return 1;
    }
    PyObject *path = PyUnicode_DecodeFSDefault(modules);
    python_ready = path && PyList_Insert(PySys_GetObject("path"), 0, path) == 0;
    Py_XDECREF(path);
    if (!python_ready) PyErr_Print();
    PyEval_SaveThread();
    pthread_mutex_unlock(&python_lock);
    return python_ready ? 0 : 1;
}

static int call_userland(const char *name, PyObject *args, int log) {
    PyObject *module = args ? PyImport_ImportModule("linuxarm64") : NULL;
    PyObject *function = module ? PyObject_GetAttrString(module, name) : NULL;
    PyObject *result = function ? PyObject_CallObject(function, args) : NULL;
    long status = result ? PyLong_AsLong(result) : 126;
    if (PyErr_Occurred()) {
        PyObject *error = PyErr_GetRaisedException();
        PyObject *message = error ? PyObject_Str(error) : NULL;
        const char *text = message ? PyUnicode_AsUTF8(message) : NULL;
        if (text) dprintf(log, "%s\n", text);
        if (error) PyErr_DisplayException(error);
        Py_XDECREF(error);
        Py_XDECREF(message);
        PyErr_Clear();
        status = 126;
    }
    Py_XDECREF(result);
    Py_XDECREF(function);
    Py_XDECREF(module);
    Py_XDECREF(args);
    return (int)status;
}

int aos_ipad_unpack(const char *home, const char *modules, const char *engine, const char *archive, const char *destination) {
    if (initialize_python(home, modules, engine)) return 126;
    PyGILState_STATE state = PyGILState_Ensure();
    int status = call_userland("unpack_embedded", Py_BuildValue("(ss)", archive, destination), STDERR_FILENO);
    PyGILState_Release(state);
    return status;
}

int aos_ipad_run(const char *home, const char *modules, const char *engine, const char *root,
                 const char *profile, int control, int wire, int log, AOSiPadFrames *frames) {
    if (initialize_python(home, modules, engine)) return 126;
    PyGILState_STATE state = PyGILState_Ensure();
    frames->wire = wire;
    const char *profile_frames = getenv("AGENTICOS_PROFILE_DESKTOP");
    pthread_mutex_lock(&frames->lock);
    if (profile_frames && !strcmp(profile_frames, "1")) frames->pacing_log = log;
    pthread_mutex_unlock(&frames->lock);
    PyObject *capsule = PyCapsule_New(frames, "AgenticOS.Frames", NULL);
    PyObject *present = capsule ? PyCFunction_NewEx(&frame_callback, capsule, NULL) : NULL;
    PyObject *graphics = aos_ipad_graphics(log);
    PyObject *args = present && graphics ? Py_BuildValue("(ssiiiOOII)", root, profile, control, wire, log,
        present, graphics, frames->width, frames->height) : NULL;
    Py_XDECREF(present);
    Py_XDECREF(capsule);
    int status = call_userland("run_embedded", args, log);
    if (graphics) aos_ipad_graphics_report(graphics);
    Py_XDECREF(graphics);
    pthread_mutex_lock(&frames->lock);
    uint64_t sequence = frames->sequence, presentations = frames->presentations, copied = frames->copied_bytes;
    frames->pacing_log = -1;
    pthread_mutex_unlock(&frames->lock);
    dprintf(log, "ipad_frame_transfer frames=%llu presented=%llu bytes=%llu full_bytes=%llu\n",
            (unsigned long long)sequence, (unsigned long long)presentations, (unsigned long long)copied,
            (unsigned long long)(sequence * frames->row_bytes * frames->height));
    PyGILState_Release(state);
    return status;
}
#endif
