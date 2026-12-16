// 連結上游 runtime_dir.cpp，驗證啟動參數與 ART 路徑。此工具不執行 APK。
#include "runtime/runtime_dir.h"
#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char **argv) {
    using namespace acl::runtime;
    const std::string root = "/usr/local/lib/a4l-runtime";
    if (argc!=5 || std::string(argv[1])!="run" || std::string(argv[2])!="/sample file.apk" ||
        std::string(argv[3])!="--runtime="+root || std::string(argv[4])!="--present-frames=0")
        return 2;
    RuntimeDirPlan plan;
    std::string error;
    if (!runtime_dir_plan(root, runtime_dir_host_arch(), plan, error)) {
        std::cerr << error << '\n';
        return 3;
    }
    if (std::getenv("ACL_RUNTIME_REEXEC") || std::getenv("ACL_ART_HOME")) return 4;
    runtime_dir_apply(plan, nullptr);
    if (plan.art_dir!=root+"/art" || plan.lib_dir!=root+"/art/lib64" ||
        !std::getenv("ACL_ART_HOME") || plan.art_dir!=std::getenv("ACL_ART_HOME") ||
        !std::getenv("ACL_PRESENT_GPU") || std::string(std::getenv("ACL_PRESENT_GPU"))!="1")
        return 5;
    std::cout << "上游 a4l 執行目錄與 GPU 請求核對通過\n";
}
