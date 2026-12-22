#!/bin/sh
# 用實際 Metal 指令核對閒置回收、同位址寫回與仍在使用的資源。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-transfer.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cat >"$work/main.m" <<'OBJC'
#import "iPadGraphics.m"
#include <assert.h>

static uint64_t footprint(void) {
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    assert(task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS);
    return info.phys_footprint;
}

int main(void) {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [device newCommandQueue];
        const NSUInteger mib = 1 << 20, size = 96 * mib;
        assert(queue && ![[AOSMetalTransfer alloc] initWithLength:size - 1]);
        AOSMetalTransfer *transfer = [[AOSMetalTransfer alloc] initWithLength:size];
        uint8_t *address = (void *)transfer.pages.address;
        assert(address && [transfer bind:device]);
        printf("%s，傳輸區 %lu MiB\n", device.name.UTF8String, size / mib);
        for (unsigned i = 0; i < 4; ++i) {
            @autoreleasepool {
                assert((void *)transfer.pages.address == address);
                for (NSUInteger offset = 0; offset < size; offset += getpagesize()) assert(!address[offset]);
                assert(!address[size-1]);
                // 客體在送出第一筆新工作以前，已透過原指標寫入來源。
                memset(address, i + 1, size);
                assert([transfer bind:device]);
                id<MTLBuffer> held = transfer.storage;
                assert(held.contents == address && [transfer bind:device] && held == transfer.storage);
                assert(![transfer discard] && held == transfer.storage && address[0] == i + 1);
                id<MTLBuffer> readback = [device newBufferWithLength:4 options:MTLResourceStorageModeShared];
                id<MTLCommandBuffer> command = [queue commandBuffer];
                id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
                [blit copyFromBuffer:held sourceOffset:size-4 toBuffer:readback destinationOffset:0 size:4];
                [blit fillBuffer:held range:NSMakeRange(0, size) value:10+i];
                [blit endEncoding];
                [command commit];
                [command waitUntilCompleted];
                assert(command.status == MTLCommandBufferStatusCompleted);
                assert(*(uint32_t *)readback.contents == (i + 1) * 0x01010101u);
                assert(address[0] == 10+i && address[size-1] == 10+i);
            }
            uint64_t before = footprint();
            assert([transfer discard]);
            uint64_t after = footprint();
            assert(!transfer.storage && !address[0] && !address[size-1]);
            printf("第 %u 輪，程序實體記憶體 %.2f → %.2f MiB，差額 %.2f MiB\n",
                   i + 1, (double)before/mib, (double)after/mib, ((double)before - after)/mib);
        }
        // 客體可先解除映射，仍持有 Metal 緩衝區的命令必須能繼續存取。
        assert([transfer bind:device]);
        id<MTLBuffer> last = transfer.storage;
        address[0] = 42;
        transfer = nil;
        assert(*(uint8_t *)last.contents == 42);
        puts("忙碌保護、同位址重綁、客體與 GPU 雙向讀寫及解除映射後的生命週期通過。");
    }
}
OBJC
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip "$work/main.m" -o "$work/check"
"$work/check"
