"""在同一個客體內持有並交付 SCM_RIGHTS，不向 Darwin 傳送控制訊息。"""
import errno
import struct

from unicorn import UC_PROT_WRITE


def parse_control(guest, pointer, size, credentials):
    files = []
    explicit = False
    if size and (not pointer or size < 16 or size > 4096):
        raise OSError(errno.EINVAL, "控制區長度")
    while size >= 16:
        length, level, kind = guest.get(pointer, "<Qii")
        if not 16 <= length <= size:
            raise OSError(errno.EINVAL, "控制訊息長度")
        if (level, kind) == (1, 1):
            if (length - 16) % 4 or len(files) + (length - 16) // 4 > 253:
                raise OSError(errno.EINVAL, "描述符數目")
            for offset in range(16, length, 4):
                number, = guest.get(pointer + offset, "<i")
                file = guest.descriptor(number)
                if not guest.transferable(file):
                    return -95
                files.append(file)
        elif (level, kind) == (1, 2) and credentials:
            if length != 28:
                return -22
            if guest.get(pointer + 16, "<iII") != credentials:
                return -1
            explicit = True
        else:
            return -95
        step = (length + 7) & ~7
        pointer += step
        size -= step
    return files, explicit


def retain(guest, receiver, files):
    if not files:
        return ()
    if guest.seqpacket_budget.inflight + len(files) > 1024:
        raise OSError(errno.ENOBUFS, "客體傳送佇列已滿")
    # 佇列不能持有自身，亦不能透過其他待領取的通訊端形成循環。
    pending = [(files, 0)]
    visited = set()
    while pending:
        group, depth = pending.pop()
        for file in group:
            device = file.device
            if device is receiver or depth > 32:
                raise OSError(errno.ELOOP, "描述符循環")
            if id(device) not in visited:
                visited.add(id(device))
                if hasattr(device, "queued_rights"):
                    pending.extend((batch, depth + 1) for batch in device.queued_rights() if batch)
    held = []
    try:
        for file in files:
            held.append(file.copy(cloexec=False))
            guest.seqpacket_budget.inflight += 1
    except BaseException:
        discard(guest, held)
        raise
    return held


def discard(guest, held):
    for file in held:
        guest.seqpacket_budget.inflight -= 1
        guest.close_file(file, queued=True)


def deliver(guest, held, pointer, capacity, cloexec):
    """控制區不足時只交付完整項目，回傳對齊長度與 MSG_CTRUNC。"""
    count = min(len(held), max(0, (capacity - 16) // 4)) if pointer else 0
    if not count:
        return 0, 8 if held else 0
    if not guest.mapped_with_permission(pointer, pointer + 16 + 4 * count, UC_PROT_WRITE):
        raise OSError(errno.EFAULT, "控制區")
    installed = []
    try:
        for file in held[:count]:
            if len(guest.files) >= 1024:
                break
            try:
                copy = file.copy(cloexec=cloexec)
            except OSError as error:
                if error.errno in (errno.EMFILE, errno.ENFILE):
                    break
                raise
            try:
                installed.append(guest.new_fd(copy))
            except BaseException:
                guest.close_file(copy, queued=True)
                raise
        if not installed:
            return 0, 8
        size = 16 + 4 * len(installed)
        guest.uc.mem_write(pointer, struct.pack(f"<Qii{len(installed)}i", size, 1, 1, *installed))
        return min(capacity, (size + 7) & ~7), 8 if len(installed) < len(held) else 0
    except BaseException:
        for number in installed:
            guest.close_file(guest.files.pop(number), queued=True)
        raise
