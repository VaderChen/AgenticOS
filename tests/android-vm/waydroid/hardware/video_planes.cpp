// 使用小型非阻塞通訊端強制部分寫入，驗證長寬、色彩及列尾填充。
#include "../../../../linux/waydroid/hardware/video_planes.h"
#include "../../../../linux/waydroid/hardware/video_receive.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <vector>

static void verify(unsigned w, unsigned h, unsigned extraY, unsigned extraUV) {
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    int size = 4096;
    assert(!setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof size));
    assert(!fcntl(pair[0], F_SETFL, O_NONBLOCK));
    VideoReply reply{VIDEO_V1, 0, w, h};
    std::vector<uint8_t> expected(sizeof reply);
    memcpy(expected.data(), &reply, sizeof reply);
    std::vector<uint8_t> pixels[2];
    aos_video::Plane planes[2];
    for (unsigned p = 0; p < 2; ++p) {
        size_t stride = w + (p ? extraUV : extraY);
        pixels[p].resize(stride * (h >> p), 0xff);
        planes[p] = {pixels[p].data(), stride, h >> p};
        for (unsigned y = 0; y < (h >> p); ++y)
            for (unsigned x = 0; x < w; ++x) {
                uint8_t b = (x + 7 * y + 11 * p) % 255;
                pixels[p][y * stride + x] = b;
                expected.push_back(b);
            }
    }
    std::vector<uint8_t> result(expected.size());
    std::thread reader([&] {
        assert(recvAll(pair[1], result.data(), result.size()));
        uint8_t b;
        assert(read(pair[1], &b, 1) == 0);
    });
    assert(aos_video::sendFrame(pair[0], reply, planes));
    close(pair[0]);
    reader.join();
    close(pair[1]);
    assert(result == expected);
}

// 同一個非阻塞通道連續收兩幀，檢查色度順序、非整數批數、未覆寫的填充和短讀。
static void receive(int w, int h, int padding, int step) {
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    int size = 4096;
    assert(!setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof size));
    assert(!fcntl(pair[1], F_SETFL, O_NONBLOCK));
    std::vector<uint8_t> data(w*h*3/2);
    for (size_t i = 0; i < data.size(); ++i) data[i] = i % 251;
    std::thread sender([&] {
        for (int i = 0; i < 2; ++i) assert(sendAll(pair[0], data.data(), data.size()));
        assert(sendAll(pair[0], data.data(), data.size()-1));
        close(pair[0]);
    });
    int pitch = w + padding, uv = w/2*step + padding;
    std::vector<uint8_t> y(pitch*h, 255), u(uv*h/2, 255), v(u);
    aos_video::FrameReader frame;
    aos_video::OutputPlane py{y.data(),pitch,1}, pu{u.data(),uv,step}, pv{v.data(),uv,step};
    assert(!frame.receive(pair[1], w, h, {y.data(),w-1,1}, pu, pv));
    assert(!frame.receive(pair[1], w, h, py, {nullptr,uv,step}, pv));
    assert(!frame.receive(pair[1], w, h, py, pu, {v.data(),uv,0}));
    for (int n = 0; n < 2; ++n) {
        assert(frame.receive(pair[1], w, h, py, pu, pv));
        for (int i = 0; i < pitch*h; ++i)
            assert(y[i] == (i%pitch < w ? data[i/pitch*w+i%pitch] : 255));
        for (int i = 0; i < uv*h/2; ++i) {
            bool pixel = i%uv < w/2*step && (i%uv)%step == 0;
            int at = w*h + i/uv*w + (i%uv)/step*2;
            assert(u[i] == (pixel ? data[at] : 255));
            assert(v[i] == (pixel ? data[at+1] : 255));
        }
    }
    assert(!frame.receive(pair[1], w, h, py, pu, pv));
    sender.join();
    close(pair[1]);
}

int main() {
    receive(1920, 1080, 0, 1);
    receive(854, 480, 42, 1);
    receive(640, 512, 16, 2);
    receive(2, 2, 1, 1);
    verify(854, 480, 42, 106);
    verify(1920, 1080, 0, 0);
    verify(640, 512, 0, 16);
    verify(2, 170, 1, 1); // 表頭及 255 列剛好構成一批。
    uint8_t tiny[4]{};
    aos_video::Plane planes[] = {{tiny, 2, 2}, {tiny, 1, 1}};
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!aos_video::sendFrame(pair[0], {VIDEO_V1, 0, 2, 2}, planes));
    planes[1] = {tiny, 2, 0};
    assert(!aos_video::sendFrame(pair[0], {VIDEO_V1, 0, 2, 2}, planes));
    planes[1] = {nullptr, 2, 1};
    assert(!aos_video::sendFrame(pair[0], {VIDEO_V1, 0, 2, 2}, planes));
    close(pair[0]);
    assert(read(pair[1], tiny, 1) == 0);
    close(pair[1]);
    puts("NV12 連續、跨列、分批、部分讀寫、解交錯、截斷與無效平面檢查通過");
}
