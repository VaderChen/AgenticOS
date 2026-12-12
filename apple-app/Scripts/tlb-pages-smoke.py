"""核對客體重寫指令後，單頁、跨頁及同索引的翻譯快取均可看到新指令。"""
import struct

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2


def check():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    writer = 0x10000
    cpu.mem_map(writer, 4096)
    cpu.mem_write(writer, struct.pack("<I", 0xb9000020))  # str w0, [x1]
    sites = [0x2000000 + index * 0x1000000 for index in range(12)]
    for base in sites:
        cpu.mem_map(base, 8192)

    def store(address, opcode):
        cpu.reg_write(UC_ARM64_REG_X0, opcode)
        cpu.reg_write(UC_ARM64_REG_X1, address)
        cpu.emu_start(writer, writer + 4)

    for offset in (0, 4088, 4092):
        for value in range(1, 10):
            for base in sites:
                pc = base + offset
                store(pc, 0x52800002 | (value << 5))  # mov w2, #value
                store(pc + 4, 0x11000042 | (value << 10))  # add w2, w2, #value
            for base in reversed(sites):
                pc = base + offset
                cpu.emu_start(pc, pc + 8)
                assert cpu.reg_read(UC_ARM64_REG_X2) == 2 * value
                store(pc + 4, 0x11000442)
                cpu.emu_start(pc, pc + 8)
                assert cpu.reg_read(UC_ARM64_REG_X2) == value + 1
    print("單頁、頁尾與跨頁重寫以及同索引頁面交替執行通過")


if __name__ == "__main__":
    check()
