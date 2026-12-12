"""AArch64 Linux 的訊號處置、遮罩與同步非法指令訊號。"""

import errno
import struct

from unicorn.arm64_const import (UC_ARM64_REG_FP, UC_ARM64_REG_FPCR, UC_ARM64_REG_FPSR, UC_ARM64_REG_LR,
                                UC_ARM64_REG_NZCV, UC_ARM64_REG_PC, UC_ARM64_REG_Q0, UC_ARM64_REG_Q31,
                                UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_X28)

SIGILL = 4
UNCATCHABLE = (1 << 8) | (1 << 18)
SIGINFO_SIZE = 128
STACK_OFFSET = SIGINFO_SIZE + 16
MASK_OFFSET = SIGINFO_SIZE + 40
CONTEXT_OFFSET = SIGINFO_SIZE + 176
SIMD_OFFSET = CONTEXT_OFFSET + 288
FRAME_SIZE = SIMD_OFFSET + 4096
FPSIMD = 0x46508001
GENERAL = (*range(UC_ARM64_REG_X0, UC_ARM64_REG_X28 + 1), UC_ARM64_REG_FP, UC_ARM64_REG_LR,
           UC_ARM64_REG_SP, UC_ARM64_REG_PC, UC_ARM64_REG_NZCV)
VECTORS = tuple(range(UC_ARM64_REG_Q0, UC_ARM64_REG_Q31 + 1))


class SignalState:
    def __init__(self, guest, trampoline):
        self.guest = guest
        self.actions = {}
        self.trampoline = trampoline

    def dispositions(self):
        separate = self.guest.thread.signal_actions
        return self.actions if separate is None else separate

    def action(self, number, new, old, size, *_):
        if size != 8 or not 1 <= number <= 64 or new and UNCATCHABLE & (1 << (number - 1)):
            return -errno.EINVAL
        actions = self.dispositions()
        current = actions.get(number, (0, 0, 0, 0))
        updated = self.guest.get(new, "<4Q") if new else None
        if old:
            self.guest.put(old, "<4Q", *current)
        if updated is not None:
            actions[number] = updated
        return 0

    def mask(self, how, new, old, size, *_):
        if size != 8 or (new and how not in (0, 1, 2)):
            return -errno.EINVAL
        thread = self.guest.thread
        current = thread.signal_mask
        if new:
            value, = self.guest.get(new, "<Q")
        if old:
            self.guest.put(old, "<Q", current)
        if new:
            thread.signal_mask = (current | value if how == 0 else current & ~value if how == 1
                                  else value) & ~UNCATCHABLE
        return 0

    def altstack(self, new, old, *_):
        thread = self.guest.thread
        base, flags, length = thread.signal_stack
        sp = self.guest.uc.reg_read(UC_ARM64_REG_SP)
        active = base < sp <= base + length
        if new:
            updated = self.guest.get(new, "<QI4xQ")
            if active:
                return -errno.EPERM
            if updated[1] not in (0, 2):
                return -errno.EINVAL
            if updated[1] == 0 and (updated[2] < 2048 or updated[0] + updated[2] > 1 << 48):
                return -errno.ENOMEM
        if old:
            self.guest.put(old, "<QI4xQ", base, flags | active, length)
        if new:
            thread.signal_stack = (0, 2, 0) if updated[1] == 2 else updated
        return 0

    def deliver(self, number, code, address=0, *, syscall=None, error=0, restore_mask=None):
        guest = self.guest
        thread = guest.thread
        actions = self.dispositions()
        handler, flags, restorer, mask = actions.get(number, (0, 0, 0, 0))
        bit = 1 << (number - 1)
        if handler <= 1 or thread.signal_mask & bit:
            return False
        cpu = guest.uc
        registers = cpu.reg_read_batch(GENERAL)
        stack = registers[31]
        base, stack_flags, length = thread.signal_stack
        on_stack = base < stack <= base + length
        if flags & 0x08000000 and not stack_flags and not on_stack:
            stack = base + length
        frame = (stack - FRAME_SIZE) & -16
        data = bytearray(FRAME_SIZE)
        struct.pack_into("<iii4xQ", data, 0, number, error, code, address)
        if syscall is not None:
            # SIGSYS 的 siginfo_t 在 si_call_addr 後存放系統呼叫編號及架構。
            struct.pack_into("<II", data, 24, syscall & 0xffffffff, 0xc00000b7)
        struct.pack_into("<QI4xQ", data, STACK_OFFSET, base, stack_flags | on_stack, length)
        struct.pack_into("<Q", data, MASK_OFFSET, thread.signal_mask if restore_mask is None else restore_mask)
        struct.pack_into("<35Q", data, CONTEXT_OFFSET, address, *registers)
        struct.pack_into("<4I", data, SIMD_OFFSET, FPSIMD, 528, cpu.reg_read(UC_ARM64_REG_FPSR),
                         cpu.reg_read(UC_ARM64_REG_FPCR))
        for index, value in enumerate(cpu.reg_read_batch(VECTORS)):
            offset = SIMD_OFFSET + 16 * (1 + index)
            data[offset:offset + 16] = value.to_bytes(16, "little")
        cpu.mem_write(frame, bytes(data))
        if flags & 0x80000000:
            del actions[number]
        thread.signal_mask |= (mask | (0 if flags & 0x40000000 else bit)) & ~UNCATCHABLE
        cpu.reg_write_batch(((UC_ARM64_REG_X0, number), (UC_ARM64_REG_X0 + 1, frame),
                             (UC_ARM64_REG_X0 + 2, frame + SIGINFO_SIZE),
                             (UC_ARM64_REG_SP, frame),
                             (UC_ARM64_REG_LR, restorer if flags & 0x04000000 and restorer else self.trampoline)))
        cpu.reg_write(UC_ARM64_REG_PC, handler)
        cpu.emu_stop()
        return True

    def sigreturn(self, *_):
        cpu = self.guest.uc
        thread = self.guest.thread
        frame = cpu.reg_read(UC_ARM64_REG_SP)
        data = cpu.mem_read(frame, FRAME_SIZE)
        registers = struct.unpack_from("<34Q", data, CONTEXT_OFFSET + 8)
        magic, size, fpsr, fpcr = struct.unpack_from("<4I", data, SIMD_OFFSET)
        if magic != FPSIMD or size != 528 or registers[31] & 15:
            return -errno.EINVAL
        thread.signal_mask = struct.unpack_from("<Q", data, MASK_OFFSET)[0] & ~UNCATCHABLE
        thread.signal_stack = struct.unpack_from("<QI4xQ", data, STACK_OFFSET)
        thread.signal_stack = (thread.signal_stack[0], thread.signal_stack[1] & ~1, thread.signal_stack[2])
        for index, register in enumerate(VECTORS):
            offset = SIMD_OFFSET + 16 * (1 + index)
            cpu.reg_write(register, int.from_bytes(data[offset:offset + 16], "little"))
        cpu.reg_write(UC_ARM64_REG_FPSR, fpsr)
        cpu.reg_write(UC_ARM64_REG_FPCR, fpcr)
        cpu.reg_write_batch(tuple(zip(GENERAL[:-1], registers[:-1])))
        cpu.reg_write(UC_ARM64_REG_NZCV, registers[-1] & 0xf0000000)
        cpu.reg_write(UC_ARM64_REG_PC, registers[32])
        cpu.emu_stop()
        return registers[0]
