#import <AudioToolbox/AudioToolbox.h>
#import <TargetConditionals.h>
#import <AVFoundation/AVFoundation.h>
#if TARGET_OS_OSX
#import <CoreAudio/CoreAudio.h>
#endif

#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    AudioQueueRef queue;
    AudioQueueBufferRef buffers[3];
    pthread_mutex_t lock;
    uint8_t *ring;
    uint32_t capacity, frame_bytes, quantum;
    float output_gain, recovery_frames;
    uint64_t written, queued, completed;
    int wake;
    bool external_ring, capture, draining, stopping, finished, failed;
} GuestAudio;

static void wake_guest(GuestAudio *audio) {
    const uint8_t byte = 1;
    (void)write(audio->wake, &byte, 1);
}

static void audio_error(GuestAudio *audio) {
    pthread_mutex_lock(&audio->lock);
    audio->failed = true;
    pthread_mutex_unlock(&audio->lock);
    wake_guest(audio);
}

static void queue_state(void *context, AudioQueueRef queue, AudioQueuePropertyID property) {
    GuestAudio *audio = context;
    UInt32 running = 0, size = sizeof(running);
    if (AudioQueueGetProperty(queue, property, &running, &size) || running) return;
    pthread_mutex_lock(&audio->lock);
    if (audio->stopping) {
        audio->finished = true;
        audio->completed = audio->queued;
    } else {
        audio->failed = true;
    }
    pthread_mutex_unlock(&audio->lock);
    wake_guest(audio);
}

// 在客體音量控制前保留雙聲道的相對音量。僅修改交給 AudioQueue 的副本。
static void level_output(GuestAudio *audio, int16_t *data, unsigned frames) {
    if (!frames) return;
    unsigned channels = audio->frame_bytes / 2;
    int peak = 0;
    for (unsigned i=0; i<frames*channels; ++i) {
        int sample = abs((int)data[i]);
        if (sample>peak) peak=sample;
    }
    float ceiling = peak>21189 ? 31784.f/peak : 1.5f;
    float start = fminf(audio->output_gain,ceiling);
    audio->output_gain = start+(ceiling-start)*fminf(1.f,frames/audio->recovery_frames);
    float step = (audio->output_gain-start)/frames;
    for (unsigned i=0; i<frames; ++i) {
        float gain=start+i*step;
        for (unsigned ch=0; ch<channels; ++ch) {
            data[i*channels+ch]=(int16_t)lrintf(data[i*channels+ch]*gain);
        }
    }
}

static void queue_output(void *context, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    GuestAudio *audio = context;
    pthread_mutex_lock(&audio->lock);
    uintptr_t completed = (uintptr_t)buffer->mUserData;
    audio->completed += completed;
    buffer->mUserData = NULL;
    uint32_t frames = (uint32_t)(audio->written - audio->queued);
    if (frames > audio->quantum) frames = audio->quantum;
    bool stop = audio->draining && !frames;
    bool request_stop = stop && !audio->stopping;
    if (request_stop) audio->stopping = true;
    uint32_t offset = (uint32_t)(audio->queued % audio->capacity);
    uint32_t first = frames < audio->capacity - offset ? frames : audio->capacity - offset;
    uint32_t bytes = audio->frame_bytes;
    if (!stop && !audio->failed) {
        uint8_t *data = buffer->mAudioData;
        memcpy(data, audio->ring + (size_t)offset * bytes, (size_t)first * bytes);
        memcpy(data + (size_t)first * bytes, audio->ring, (size_t)(frames - first) * bytes);
        level_output(audio, (int16_t *)data, frames);
        uint32_t output_frames = audio->draining ? frames : audio->quantum;
        memset(data + (size_t)frames * bytes, 0, (size_t)(output_frames - frames) * bytes);
        buffer->mAudioDataByteSize = output_frames * bytes;
        buffer->mUserData = (void *)(uintptr_t)frames;
        audio->queued += frames;
    }
    bool submit = !stop && !audio->failed;
    pthread_mutex_unlock(&audio->lock);
    if (request_stop) {
        if (AudioQueueStop(queue, false)) audio_error(audio);
    } else if (submit && AudioQueueEnqueueBuffer(queue, buffer, 0, NULL)) {
        audio_error(audio);
    }
    // 補靜音不會釋放客體的播放空間，停止與錯誤另有通知。
    if (completed) wake_guest(audio);
}

static void write_ring(GuestAudio *audio, const void *source, unsigned frames) {
    unsigned offset = (unsigned)(audio->written % audio->capacity);
    unsigned first = frames < audio->capacity - offset ? frames : audio->capacity - offset;
    size_t bytes = audio->frame_bytes;
    memcpy(audio->ring + offset * bytes, source, first * bytes);
    memcpy(audio->ring, (const uint8_t *)source + first * bytes, (frames - first) * bytes);
    audio->written += frames;
}

static void queue_input(void *context, AudioQueueRef queue, AudioQueueBufferRef buffer,
                        const AudioTimeStamp *timestamp, UInt32 packets, const AudioStreamPacketDescription *descriptions) {
    (void)timestamp;
    (void)packets;
    (void)descriptions;
    GuestAudio *audio = context;
    pthread_mutex_lock(&audio->lock);
    unsigned frames = buffer->mAudioDataByteSize / audio->frame_bytes;
    if (frames > audio->capacity - (audio->written - audio->completed)) audio->failed = true;
    bool submit = !audio->failed;
    if (submit) write_ring(audio, buffer->mAudioData, frames);
    pthread_mutex_unlock(&audio->lock);
    if (submit && AudioQueueEnqueueBuffer(queue, buffer, 0, NULL)) audio_error(audio);
    wake_guest(audio);
}

void aos_audio_close(GuestAudio *audio) {
    if (!audio) return;
    if (audio->queue) {
        AudioQueueRemovePropertyListener(audio->queue, kAudioQueueProperty_IsRunning, queue_state, audio);
        AudioQueueDispose(audio->queue, true);
    }
    pthread_mutex_destroy(&audio->lock);
    if (!audio->external_ring) free(audio->ring);
    free(audio);
}

int aos_audio_input_authorized(void) {
    return [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] == AVAuthorizationStatusAuthorized;
}

void aos_audio_request_input(void) {
    if ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] == AVAuthorizationStatusNotDetermined)
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL allowed) {
            (void)allowed;
        }];
}

// 只列出有對應串流的端點。AudioObjectID 會隨插拔改變，偏好一律使用 UID。
bool aos_audio_routes(char *buffer, unsigned capacity) {
#if TARGET_OS_OSX
    @autoreleasepool {
        AudioObjectPropertyAddress prop = {kAudioHardwarePropertyDevices,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 bytes = 0;
        if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &prop, 0, NULL, &bytes)) return false;
        NSMutableData *storage = [NSMutableData dataWithLength:bytes];
        AudioDeviceID *devices = storage.mutableBytes;
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &prop, 0, NULL, &bytes, devices)) return false;
        NSMutableArray *rows = [NSMutableArray array];
        for (unsigned i = 0; i < bytes / sizeof(AudioDeviceID); ++i) {
            AudioDeviceID device = devices[i];
            prop.mScope = kAudioObjectPropertyScopeGlobal;
            prop.mSelector = kAudioDevicePropertyDeviceUID;
            CFStringRef uid = NULL, name = NULL;
            UInt32 size = sizeof(uid);
            if (AudioObjectGetPropertyData(device, &prop, 0, NULL, &size, &uid) || !uid) continue;
            NSString *key = CFBridgingRelease(uid);
            prop.mSelector = kAudioObjectPropertyName;
            size = sizeof(name);
            if (AudioObjectGetPropertyData(device, &prop, 0, NULL, &size, &name) || !name) continue;
            NSString *label = CFBridgingRelease(name);
            prop.mSelector = kAudioDevicePropertyStreams;
            for (int input = 0; input <= 1; ++input) {
                prop.mScope = input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
                if (!AudioObjectGetPropertyDataSize(device, &prop, 0, NULL, &size) && size)
                    [rows addObject:@[input ? @"input" : @"output", key, label]];
            }
        }
        NSData *json = [NSJSONSerialization dataWithJSONObject:rows options:0 error:nil];
        if (!json || json.length >= capacity) return false;
        memcpy(buffer, json.bytes, json.length);
        buffer[json.length] = 0;
        return true;
    }
#else
    return false;
#endif
}

bool aos_audio_device_name(bool capture, char *name, unsigned size) {
    if (!size) return false;
    @autoreleasepool {
        #if TARGET_OS_OSX
        AudioObjectPropertyAddress address = {
            capture ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
        };
        AudioDeviceID device = kAudioObjectUnknown;
        UInt32 length = sizeof device;
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL, &length, &device) ||
            device == kAudioObjectUnknown) return false;
        address.mSelector = kAudioObjectPropertyName;
        CFStringRef label = NULL;
        length = sizeof label;
        if (AudioObjectGetPropertyData(device, &address, 0, NULL, &length, &label) || !label) return false;
        const bool valid = CFStringGetCString(label, name, size, kCFStringEncodingUTF8);
        CFRelease(label);
        return valid;
        #else
        AVAudioSessionRouteDescription *route = AVAudioSession.sharedInstance.currentRoute;
        AVAudioSessionPortDescription *port = (capture ? route.inputs : route.outputs).firstObject;
        const char *label = port.portName.UTF8String;
        if (!label) label = capture ? "Apple PCM Input" : "Apple PCM Output";
        strlcpy(name, label, size);
        return true;
        #endif
    }
}

int aos_audio_set_volume(GuestAudio *audio, unsigned percent) {
    if (audio->capture || percent > 100) return -1;
    return AudioQueueSetParameter(audio->queue, kAudioQueueParam_Volume, (Float32)percent / 100);
}

GuestAudio *aos_audio_open(unsigned rate, unsigned channels, unsigned period, unsigned capacity,
                           int wake, bool capture, void *ring, const char *route) {
    if (rate < 8000 || rate > 96000 || channels < 1 || channels > 2 ||
        period < 64 || period > capacity || capacity > 131072) return NULL;
    GuestAudio *audio = calloc(1, sizeof(*audio));
    if (!audio) return NULL;
    if (pthread_mutex_init(&audio->lock, NULL)) {
        free(audio);
        return NULL;
    }
    audio->wake = wake;
    audio->capture = capture;
    audio->capacity = capacity;
    audio->frame_bytes = channels * 2;
    audio->output_gain = 1.5f;
    audio->recovery_frames = rate*0.2f;
    audio->quantum = period < 1024 ? period : 1024;
    audio->external_ring = ring != NULL;
    audio->ring = ring ? ring : malloc((size_t)capacity * audio->frame_bytes);
    AudioStreamBasicDescription format = {
        .mSampleRate = rate,
        .mFormatID = kAudioFormatLinearPCM,
        .mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
        .mBytesPerPacket = audio->frame_bytes,
        .mFramesPerPacket = 1,
        .mBytesPerFrame = audio->frame_bytes,
        .mChannelsPerFrame = channels,
        .mBitsPerChannel = 16,
    };
    OSStatus result = capture ? AudioQueueNewInput(&format, queue_input, audio, NULL, NULL, 0, &audio->queue)
                              : AudioQueueNewOutput(&format, queue_output, audio, NULL, NULL, 0, &audio->queue);
#if TARGET_OS_OSX
    if (!result && route && *route) {
        CFStringRef uid = CFStringCreateWithCString(NULL, route, kCFStringEncodingUTF8);
        result = uid ? AudioQueueSetProperty(audio->queue, kAudioQueueProperty_CurrentDevice,
                                             &uid, sizeof uid) : -1;
        if (uid) CFRelease(uid);
    }
#endif
    if (!audio->ring || result ||
        AudioQueueAddPropertyListener(audio->queue, kAudioQueueProperty_IsRunning, queue_state, audio)) {
        aos_audio_close(audio);
        return NULL;
    }
    for (unsigned i = 0; i < 3; i++) {
        if (AudioQueueAllocateBuffer(audio->queue, audio->quantum * audio->frame_bytes, &audio->buffers[i])) {
            aos_audio_close(audio);
            return NULL;
        }
        audio->buffers[i]->mUserData = NULL;
    }
    return audio;
}

int aos_audio_start(GuestAudio *audio) {
    if (audio->capture && !aos_audio_input_authorized()) return -1;
#if TARGET_OS_IPHONE
    @autoreleasepool {
        AVAudioSession *session = AVAudioSession.sharedInstance;
        if (audio->capture && ![session.category isEqualToString:AVAudioSessionCategoryPlayAndRecord]) {
            if (![session setCategory:AVAudioSessionCategoryPlayAndRecord
                             withOptions:AVAudioSessionCategoryOptionDefaultToSpeaker |
                                         AVAudioSessionCategoryOptionMixWithOthers error:NULL]) return -1;
        } else if ([session.category isEqualToString:AVAudioSessionCategorySoloAmbient] &&
            ![session setCategory:AVAudioSessionCategoryPlayback
                          withOptions:AVAudioSessionCategoryOptionMixWithOthers error:NULL]) return -1;
        if (![session setActive:YES error:NULL]) return -1;
    }
#endif
    unsigned count = sizeof(audio->buffers) / sizeof(audio->buffers[0]);
    pthread_mutex_lock(&audio->lock);
    if (!audio->capture && audio->draining) {
        // 短音效已收到 drain，只預排有樣本的緩衝區。播放啟動後再由回呼停止佇列。
        uint64_t remaining = audio->written - audio->queued;
        unsigned needed = (unsigned)((remaining + audio->quantum - 1) / audio->quantum);
        if (needed < count) count = needed;
    }
    pthread_mutex_unlock(&audio->lock);
    for (unsigned i = 0; i < count; i++) {
        if (audio->capture) {
            if (AudioQueueEnqueueBuffer(audio->queue, audio->buffers[i], 0, NULL)) return -1;
        } else {
            queue_output(audio, audio->queue, audio->buffers[i]);
        }
    }
    if (AudioQueueStart(audio->queue, NULL)) {
        audio_error(audio);
        return -1;
    }
    return 0;
}

unsigned aos_audio_write(GuestAudio *audio, const void *source, unsigned frames) {
    pthread_mutex_lock(&audio->lock);
    unsigned available = audio->capacity - (unsigned)(audio->written - audio->completed);
    if (frames > available) frames = available;
    write_ring(audio, source, frames);
    pthread_mutex_unlock(&audio->lock);
    return frames;
}

unsigned aos_audio_read(GuestAudio *audio, void *destination, unsigned frames) {
    pthread_mutex_lock(&audio->lock);
    unsigned available = (unsigned)(audio->written - audio->completed);
    if (frames > available) frames = available;
    unsigned offset = (unsigned)(audio->completed % audio->capacity);
    unsigned first = frames < audio->capacity - offset ? frames : audio->capacity - offset;
    size_t bytes = audio->frame_bytes;
    memcpy(destination, audio->ring + offset * bytes, first * bytes);
    memcpy((uint8_t *)destination + first * bytes, audio->ring, (frames - first) * bytes);
    audio->completed += frames;
    pthread_mutex_unlock(&audio->lock);
    return frames;
}

int aos_audio_commit(GuestAudio *audio, unsigned frames) {
    pthread_mutex_lock(&audio->lock);
    uint64_t buffered = audio->written - audio->completed;
    uint64_t available = audio->capture ? buffered : audio->capacity - buffered;
    int result = 0;
    if (audio->failed) result = 1;
    else if (!audio->external_ring || frames > available) result = -1;
    else if (audio->capture) audio->completed += frames;
    else audio->written += frames;
    pthread_mutex_unlock(&audio->lock);
    return result;
}

int aos_audio_status(GuestAudio *audio, uint64_t *counters) {
    pthread_mutex_lock(&audio->lock);
    counters[0] = audio->written;
    counters[1] = audio->completed;
    int flag = audio->failed ? -1 : audio->finished;
    pthread_mutex_unlock(&audio->lock);
    return flag;
}

void aos_audio_drain(GuestAudio *audio) {
    pthread_mutex_lock(&audio->lock);
    audio->draining = true;
    pthread_mutex_unlock(&audio->lock);
}
