"""在同一個 Apple 程序建立多個 ARM64 執行個體，核對位元碼配置及獨立的記憶體。"""
import struct

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1


def main():
    mib = 1 << 20
    engines = []
    for index in range(10):
        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        if index % 2:
            cpu.ctl_set_tcg_buffer_size(8 * mib)
        size = cpu.ctl_get_tcg_buffer_size()
        if index % 2:
            assert size == 8 * mib
        else:
            assert mib <= size <= 64 * mib
        cpu.mem_map(0x1000, 4096)
        cpu.mem_map(0x4000, 4096)
        cpu.mem_write(0x1000, struct.pack("<I", 0xf9000020))  # str x0, [x1]
        cpu.reg_write(UC_ARM64_REG_X0, 100 + index)
        cpu.reg_write(UC_ARM64_REG_X1, 0x4000)
        engines.append(cpu)
    for cpu in reversed(engines):
        cpu.emu_start(0x1000, 0x1004)
    for index, cpu in enumerate(engines):
        assert struct.unpack("<Q", cpu.mem_read(0x4000, 8))[0] == 100 + index
    print("十個 ARM64 執行個體的預設配置、指定配置與資料隔離均通過。")


if __name__ == "__main__":
    main()
