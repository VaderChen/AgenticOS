// 純 ARM64 客體沿用同版 vendor 的 HIDL 音訊模組及效果器。
#include <android/log.h>
#include <string>
#include <signal.h>
namespace android::hardware {
void configureRpcThreadpool(size_t, bool);
int registerPassthroughServiceImplementation(const std::string &, const std::string &, const std::string &);
void joinRpcThreadpool();
} // namespace android::hardware
int main() {
    using namespace android::hardware;
    signal(SIGPIPE, SIG_IGN);
    configureRpcThreadpool(8, true);
    for (const char *service : {"android.hardware.audio@7.1::IDevicesFactory",
                                "android.hardware.audio.effect@7.0::IEffectsFactory"}) {
        int rc = registerPassthroughServiceImplementation(service, service, "default");
        __android_log_print(rc ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO, "AOSAudio", "%s rc=%d", service, rc);
        if (rc)
            return 1;
    }
    joinRpcThreadpool();
    return 1;
}
