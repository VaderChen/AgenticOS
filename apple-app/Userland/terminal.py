"""在 Apple App 內提供 Linux PTY 與終端機的行規程。"""

from __future__ import annotations

import errno
import os
import select
import stat
import struct
from collections import deque
from dataclasses import dataclass
from itertools import count


PTMX = "/dev/ptmx"
PTS = "/dev/pts/"
QUEUE_LIMIT = 65536
LINE_LIMIT = 4096
O_NONBLOCK = 0x800
O_CLOEXEC = 0x80000
TCGETS, TCSETS, TCSETSW, TCSETSF = range(0x5401, 0x5405)
TCFLSH, TIOCSCTTY, TIOCGPGRP, TIOCSPGRP = 0x540B, 0x540E, 0x540F, 0x5410
TIOCGWINSZ, TIOCSWINSZ, FIONREAD, FIONBIO = 0x5413, 0x5414, 0x541B, 0x5421
TIOCNOTTY, TIOCGSID = 0x5422, 0x5429
TIOCGPTN, TIOCSPTLCK, TIOCGPTLCK, TIOCGPTPEER = 0x80045430, 0x40045431, 0x80045439, 0x5441
ISTRIP, INLCR, IGNCR, ICRNL, IUTF8 = 0x20, 0x40, 0x80, 0x100, 0x4000
OPOST, ONLCR = 1, 4
ISIG, ICANON, ECHO, ECHOE, ECHOK, ECHONL, NOFLSH, ECHOCTL = 1, 2, 8, 16, 32, 64, 128, 0x200
VINTR, VQUIT, VERASE, VKILL, VEOF, VTIME, VMIN, VEOL = 0, 1, 2, 3, 4, 5, 6, 11
TERM = struct.Struct("<IIIIB19s")


def require(condition, code=errno.EINVAL):
    if not condition:
        raise OSError(code, "Linux PTY")


def node(major, minor, *, inode):
    return os.stat_result((stat.S_IFCHR | 0o620, inode, 0, 1, 1000, 5, 0, 0, 0, 0),
                          {"st_rdev": (major << 8) | (minor & 255) | ((minor & ~255) << 12)})


MASTER_INFO = node(5, 2, inode=0xb000)


@dataclass
class TerminalContext:
    sid: int
    group: int
    terminal: object | None = None
    parent_signal: int = 0


class Wake:
    def __init__(self):
        self.reader, self.writer = os.pipe()
        try:
            os.set_blocking(self.reader, False)
            os.set_blocking(self.writer, False)
        except OSError:
            self.close()
            raise
        self.pending = False

    def notify(self):
        if not self.pending:
            os.write(self.writer, b"\0")
            self.pending = True

    def clear(self):
        if self.pending:
            os.read(self.reader, 1)
            self.pending = False

    def close(self):
        os.close(self.reader)
        os.close(self.writer)


class TerminalTable:
    def __init__(self, file_type):
        self.file_type = file_type
        self.pairs = {}
        self.numbers = count()

    def pair(self, path):
        name = path[len(PTS):]
        if not name.isascii() or not name.isdigit() or len(name) > 10:
            return None
        result = self.pairs.get(int(name))
        return result if result and path == result.path and result.references[0] else None

    def info(self, path, guest):
        if path in (PTMX, PTS + "ptmx"):
            return MASTER_INFO
        if path == "/dev/tty":
            return node(5, 0, inode=0xb001)
        if path.startswith(PTS):
            pair = self.pair(path)
            if pair:
                return pair.info
        return None

    def entries(self):
        return (("ptmx", stat.S_IFCHR, MASTER_INFO.st_ino), *(
            (str(pty.number), stat.S_IFCHR, pty.info.st_ino) for pty in self.pairs.values() if pty.references[0]))

    def open(self, guest, path, flags):
        if path in (PTMX, PTS + "ptmx"):
            pair = PseudoTerminal(self, next(self.numbers))
            self.pairs[pair.number] = pair
            try:
                return self.endpoint(guest, pair, 0, flags, path)
            except OSError:
                pair.close()
                raise
        if path == "/dev/tty":
            pair = guest.terminal_context.terminal
            require(pair and pair.references[0], errno.ENXIO)
        else:
            pair = self.pair(path)
            require(pair, errno.ENOENT)
        require(not pair.locked, errno.EIO)
        return self.endpoint(guest, pair, 1, flags, path)

    def endpoint(self, guest, terminal, side, flags, path):
        require(flags & 3 != 3)
        end = PtyEnd(terminal, side, flags)
        descriptor = os.dup(terminal.wake[side].reader)
        try:
            fd = guest.new_fd(self.file_type(path, descriptor, device=end, cloexec=bool(flags & O_CLOEXEC)))
        except OSError:
            os.close(descriptor)
            raise
        end.retain()
        terminal.wake[1 - side].notify()
        return fd


class PseudoTerminal:
    def __init__(self, table, number):
        self.table, self.number = table, number
        self.path = f"{PTS}{number}"
        self.info = node(136, number, inode=0xb002 + number)
        master = Wake()
        try:
            self.wake = (master, Wake())
        except OSError:
            master.close()
            raise
        self.locked = True
        self.references = [0, 0]
        self.opened_slave = False
        self.sid = self.group = 0
        self.window = (24, 80, 0, 0)
        self.attrs = (ICRNL | IUTF8 | 0x400, OPOST | ONLCR, 0x4bf, ISIG | ICANON | ECHO | ECHOE | ECHOK |
                      ECHOCTL | 0x8000 | 0x800, 0, bytes((3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22, 0, 0, 0)))
        self.input = deque()
        self.line = bytearray()
        self.output = bytearray()
        self.input_bytes = 0

    def close(self):
        self.table.pairs.pop(self.number, None)
        for wake in self.wake:
            wake.close()

    def clear_input(self):
        self.input.clear()
        self.input_bytes = 0
        self.line.clear()

    def push_input(self, data):
        self.input.append(data)
        self.input_bytes += len(data)
        self.wake[1].notify()

    def push_output(self, data):
        self.output.extend(data.replace(b"\n", b"\r\n") if self.attrs[1] & (OPOST | ONLCR) == OPOST | ONLCR else data)
        self.wake[0].notify()

    def erase(self, utf8):
        index = len(self.line) - 1
        while utf8 and index > 0 and self.line[index] & 0xc0 == 0x80:
            index -= 1
        del self.line[max(0, index):]

    def feed(self, guest, data):
        input_flags, _, _, local_flags, _, cc = self.attrs
        if not input_flags & (ISTRIP | IGNCR | ICRNL | INLCR) and not local_flags & (ICANON | ISIG | ECHO | ECHONL):
            amount = min(len(data), QUEUE_LIMIT - self.input_bytes)
            if amount:
                self.push_input(data[:amount])
            return amount
        accepted = 0
        signal_chars = {cc[VINTR]: 2, cc[VQUIT]: 3}
        for byte in data:
            if self.input_bytes >= QUEUE_LIMIT or len(self.input) >= LINE_LIMIT or len(self.output) > QUEUE_LIMIT - 4:
                break
            if input_flags & ISTRIP:
                byte &= 127
            if byte == 13 and input_flags & IGNCR:
                accepted += 1
                continue
            if byte == 13 and input_flags & ICRNL:
                byte = 10
            elif byte == 10 and input_flags & INLCR:
                byte = 13
            accepted += 1
            echo = local_flags & ECHO or byte == 10 and local_flags & ECHONL
            if local_flags & ISIG and byte and byte in signal_chars:
                if not local_flags & NOFLSH:
                    self.clear_input()
                    self.output.clear()
                    self.wake[1].notify()
                if echo:
                    self.push_output(bytes((94, byte ^ 64)) if local_flags & ECHOCTL else bytes((byte,)))
                guest.terminal_signal(self.group, signal_chars[byte])
                continue
            if local_flags & ICANON:
                if byte and byte == cc[VERASE]:
                    if self.line:
                        self.erase(bool(input_flags & IUTF8))
                        if echo:
                            self.push_output(b"\b \b" if local_flags & ECHOE else bytes((byte,)))
                    continue
                if byte and byte == cc[VKILL]:
                    self.line.clear()
                    if echo and local_flags & ECHOK:
                        self.push_output(b"\n")
                    continue
                if byte and byte == cc[VEOF]:
                    self.push_input(bytes(self.line))
                    self.line.clear()
                    continue
                if byte == 10 or byte and byte == cc[VEOL]:
                    if self.input_bytes + len(self.line) + 1 > QUEUE_LIMIT:
                        accepted -= 1
                        break
                    self.push_input(bytes(self.line) + bytes((byte,)))
                    self.line.clear()
                elif len(self.line) < LINE_LIMIT - 1:
                    self.line.append(byte)
            else:
                self.push_input(bytes((byte,)))
            if echo:
                self.push_output(bytes((94, byte ^ 64)) if local_flags & ECHOCTL and byte not in (9, 10)
                                 and (byte < 32 or byte == 127) else bytes((byte,)))
        return accepted

    def read_input(self, count):
        if not self.input:
            return b""
        if self.attrs[3] & ICANON:
            line = self.input.popleft()
            result = line[:count]
            if len(line) > count:
                self.input.appendleft(line[count:])
        else:
            chunks = []
            while self.input and count:
                raw = self.input.popleft()
                chunks.append(raw[:count])
                if len(raw) > count:
                    self.input.appendleft(raw[count:])
                count -= len(chunks[-1])
            result = b"".join(chunks)
        self.input_bytes -= len(result)
        return result


class PtyEnd:
    def __init__(self, pair, side, flags):
        self.pair, self.side = pair, side
        self.access = flags & 3
        self.nonblocking = bool(flags & O_NONBLOCK)
        self.info = pair.info if side else MASTER_INFO

    def retain(self):
        self.pair.references[self.side] += 1
        self.pair.opened_slave |= self.side == 1

    def release(self, guest):
        tty = self.pair
        tty.references[self.side] -= 1
        if not any(tty.references):
            tty.close()
        elif not tty.references[self.side]:
            tty.wake[1 - self.side].notify()
            if not self.side:
                guest.terminal_signal(tty.group, 1)

    def hungup(self):
        tty = self.pair
        return not tty.references[0] if self.side else tty.opened_slave and not tty.references[1]

    def receive_ready(self):
        tty = self.pair
        if not self.side:
            return bool(tty.output)
        if tty.attrs[3] & ICANON:
            return bool(tty.input)
        return tty.input_bytes >= tty.attrs[-1][VMIN]

    def poll(self, events):
        tty = self.pair
        tty.wake[self.side].clear()
        readable = select.POLLIN if self.receive_ready() else 0
        writable = QUEUE_LIMIT - (len(tty.output) if self.side else tty.input_bytes)
        if self.hungup():
            return events & readable | select.POLLHUP
        return events & (readable | (select.POLLOUT if writable else 0))

    def read(self, count):
        tty = self.pair
        tty.wake[self.side].clear()
        require(self.access != 1, errno.EBADF)
        if not count:
            return b""
        if self.side:
            canonical = bool(tty.attrs[3] & ICANON)
            minimum = min(count, tty.attrs[-1][VMIN])
            if not self.hungup() and (not tty.input if canonical else tty.input_bytes < minimum):
                raise BlockingIOError(errno.EAGAIN, "PTY")
            result = tty.read_input(count)
        else:
            if not tty.output:
                require(not self.hungup(), errno.EIO)
                raise BlockingIOError(errno.EAGAIN, "PTY")
            result = bytes(tty.output[:count])
            del tty.output[:count]
        tty.wake[1 - self.side].notify()
        return result

    def write(self, guest, data):
        tty = self.pair
        tty.wake[self.side].clear()
        require(self.access != 0, errno.EBADF)
        if not data:
            return 0
        require(not self.hungup(), errno.EIO)
        if self.side:
            capacity = QUEUE_LIMIT - len(tty.output)
            if tty.attrs[1] & (OPOST | ONLCR) == OPOST | ONLCR:
                # 換行擴成 CRLF 時，保留每個完整輸入位元組。
                first = data[:capacity]
                while len(first) + first.count(b"\n") > capacity:
                    first = first[:-min(len(first), len(first) + first.count(b"\n") - capacity)]
            else:
                first = data[:capacity]
            count = len(first)
            if count:
                tty.push_output(first)
        else:
            count = tty.feed(guest, data)
        if not count:
            raise BlockingIOError(errno.EAGAIN, "PTY")
        return count

    def ioctl(self, guest, request, pointer):
        tty = self.pair
        context = guest.terminal_context
        if request == TCGETS:
            guest.uc.mem_write(pointer, TERM.pack(*tty.attrs))
        elif request in (TCSETS, TCSETSW, TCSETSF):
            previous = tty.attrs
            tty.attrs = TERM.unpack(guest.uc.mem_read(pointer, TERM.size))
            if request == TCSETSF:
                tty.clear_input()
            elif previous[3] & ICANON and not tty.attrs[3] & ICANON and tty.line:
                tty.push_input(bytes(tty.line))
                tty.line.clear()
            tty.wake[1].notify()
        elif request == TIOCGPTN and not self.side:
            guest.put(pointer, "<I", tty.number)
        elif request == TIOCSPTLCK and not self.side:
            tty.locked = bool(guest.get(pointer, "<I")[0])
        elif request == TIOCGPTLCK and not self.side:
            guest.put(pointer, "<I", int(tty.locked))
        elif request == TIOCGPTPEER and not self.side:
            require(not tty.locked, errno.EIO)
            return tty.table.endpoint(guest, tty, 1, pointer, tty.path)
        elif request == TIOCSCTTY:
            require(self.side and context.sid == guest.internal_pid() and tty.sid in (0, context.sid)
                    and context.terminal in (None, tty), errno.EPERM)
            tty.sid, tty.group, context.terminal = context.sid, context.group, tty
        elif request == TIOCNOTTY:
            require(context.terminal is tty, errno.ENOTTY)
            context.terminal = None
        elif request in (TIOCGPGRP, TIOCGSID):
            require(tty.sid, errno.ENOTTY)
            guest.put(pointer, "<i", guest.visible_pid(tty.group if request == TIOCGPGRP else tty.sid))
        elif request == TIOCSPGRP:
            group, = guest.get(pointer, "<i")
            if guest.pid_ns.parent:
                require(group != guest.pid_ns.init, errno.EPERM)
                group = guest.pid_ns.init if group == 1 else group
            require(tty.sid == context.sid and context.terminal is tty, errno.ENOTTY)
            require(guest.group_exists(group, tty.sid), errno.EPERM)
            tty.group = group
        elif request == TIOCGWINSZ:
            guest.put(pointer, "<4H", *tty.window)
        elif request == TIOCSWINSZ:
            window = guest.get(pointer, "<4H")
            if window != tty.window:
                tty.window = window
                guest.terminal_signal(tty.group, 28)
        elif request == FIONREAD:
            count = tty.input_bytes if self.side else len(tty.output)
            guest.put(pointer, "<I", count)
        elif request == FIONBIO:
            self.nonblocking = bool(guest.get(pointer, "<I")[0])
        elif request == TCFLSH:
            require(pointer in (0, 1, 2))
            if pointer in (0, 2):
                tty.clear_input()
                tty.wake[0].notify()
            if pointer in (1, 2):
                tty.output.clear()
                tty.wake[1].notify()
        else:
            raise OSError(errno.ENOTTY, "Linux PTY ioctl")
        return 0
