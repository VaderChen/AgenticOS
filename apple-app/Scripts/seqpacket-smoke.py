"""驗證 Apple 使用者空間的 Unix 封包通訊與既有 Metal 工作程序。"""
import stat
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from graphics_service import GraphicsSocket
from linuxarm64 import LinuxProcess, O_CLOEXEC, O_NONBLOCK
from network import SeqPacket, SocketWait
from unicorn import UC_PROT_READ


class SeqPacketTest(unittest.TestCase):
    OUTPUT, PAYLOAD, DEST, IOV, MESSAGE, CONTROL, OPTION, SIZE, POLL, TIME = range(0x20000, 0x2a000, 4096)

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.guest = LinuxProcess(Path(scratch.name), Path(scratch.name), width=64, height=64)
        self.addCleanup(self.guest.shutdown)
        self.guest.uc.mem_map(self.OUTPUT, 0x20000)

    def pair(self, flags=O_NONBLOCK):
        self.assertEqual(self.guest.socketpair(1, 5 | flags, 0, self.OUTPUT), 0)
        return self.guest.get(self.OUTPUT, "<ii")

    def send(self, fd, data, flags=0):
        if data:
            self.guest.uc.mem_write(self.PAYLOAD, data)
        return self.guest.sendto(fd, self.PAYLOAD, len(data), flags, 0, 0)

    def receive(self, fd, size, flags=0):
        count = self.guest.recvfrom(fd, self.DEST, size, flags, 0, 0)
        data = self.guest.uc.mem_read(self.DEST, min(max(0, count), size))
        return count, bytes(data)

    def poll(self, fd, events):
        self.guest.put(self.POLL, "<ihh", fd, events, 0)
        self.guest.put(self.TIME, "<qq", 0, 0)
        ready = self.guest.ppoll(self.POLL, 1, self.TIME)
        flags = self.guest.get(self.POLL, "<ihh")[2]
        self.assertEqual(ready, int(bool(flags)))
        return flags

    def option(self, fd, number):
        self.guest.put(self.SIZE, "<I", 128)
        self.assertEqual(self.guest.getsockopt(fd, 1, number, self.OPTION, self.SIZE), 0)
        size, = self.guest.get(self.SIZE, "<I")
        return bytes(self.guest.uc.mem_read(self.OPTION, size))

    def set_option(self, fd, number, value):
        self.guest.put(self.OPTION, "<i", value)
        self.assertEqual(self.guest.setsockopt(fd, 1, number, self.OPTION, 4), 0)

    def message(self, capacity=32):
        self.guest.put(self.IOV, "<QQQQ", self.DEST, 2, self.DEST + 16, 4)
        self.guest.put(self.MESSAGE, "<QI4xQQQQi4x", 0, 0, self.IOV, 2, self.CONTROL, capacity, 0)

    def test_records_and_names(self):
        g = self.guest
        a, b = self.pair(O_NONBLOCK | O_CLOEXEC)
        self.assertTrue(g.files[a].cloexec and g.files[b].cloexec)
        self.assertTrue(stat.S_ISSOCK(g.file_stat(g.files[a]).st_mode))
        self.assertEqual(self.option(a, 3), struct.pack("<i", 5))
        self.assertEqual(self.option(a, 17), struct.pack("<iII", g.pid, 1000, 1000))
        g.put(self.SIZE, "<I", 64)
        self.assertEqual(g.getpeername(a, self.OPTION, self.SIZE), 0)
        self.assertEqual(g.get(self.SIZE, "<I"), (2,))
        self.assertEqual(g.get(self.OPTION, "<H"), (1,))
        self.assertEqual(self.receive(b, 8)[0], -11)
        self.assertEqual(self.poll(b, 5), 4)
        self.assertEqual(self.send(a, b"abcdef"), 6)
        self.assertEqual(self.send(a, b"XYZ"), 3)
        self.assertEqual(self.poll(b, 5), 5)
        self.assertEqual(self.receive(b, 3, 2 | 32), (6, b"abc"))
        self.assertEqual(self.receive(b, 2), (2, b"ab"))
        self.assertEqual(self.receive(b, 6), (3, b"XYZ"))
        self.assertEqual(self.send(a, b""), 0)
        self.assertEqual(self.poll(b, 1), 1)
        self.assertEqual(self.receive(b, 5), (0, b""))
        self.assertEqual(self.poll(b, 1), 0)
        self.assertEqual(self.send(a, b"12345"), 5)
        self.assertEqual(g.ioctl(b, 0x541b, self.OPTION), 0)
        self.assertEqual(g.get(self.OPTION, "<i"), (5,))
        self.assertEqual(g.read(b, 0, 0), 0)
        self.assertEqual(self.receive(b, 0, 32), (5, b""))

    def test_iov_and_credentials(self):
        g = self.guest
        a, b = self.pair()
        g.uc.mem_write(self.PAYLOAD, b"prefix")
        g.uc.mem_write(self.PAYLOAD + 16, b"suffix")
        g.put(self.IOV, "<QQQQ", self.PAYLOAD, 3, self.PAYLOAD + 16, 3)
        self.assertEqual(g.writev(a, self.IOV, 2), 6)
        self.message()
        self.assertEqual(g.readv(b, self.IOV, 2), 6)
        self.assertEqual(g.uc.mem_read(self.DEST, 2) + g.uc.mem_read(self.DEST + 16, 4), b"presuf")
        self.set_option(b, 16, 1)
        self.assertEqual(self.send(a, b"12345678"), 8)
        self.assertEqual(g.network.recvmsg(b, self.MESSAGE, 2 | 32 | 0x40000000), 8)
        self.assertEqual(g.get(self.MESSAGE + 40, "<Qi"), (32, 0x40000020))
        self.assertEqual(g.get(self.CONTROL, "<QiiiII"), (28, 1, 2, g.pid, 1000, 1000))
        self.message(capacity=12)
        self.assertEqual(g.network.recvmsg(b, self.MESSAGE, 0), 6)
        self.assertEqual(g.get(self.MESSAGE + 40, "<Qi"), (0, 40))
        self.message()
        g.put(self.CONTROL, "<QiiiII", 28, 1, 2, g.pid, 0, 0)
        self.assertEqual(g.network.sendmsg(a, self.MESSAGE, 0), -1)
        g.put(self.CONTROL, "<QiiiII", 28, 1, 2, g.pid, 1000, 1000)
        self.assertEqual(g.network.sendmsg(a, self.MESSAGE, 0), 6)
        self.assertEqual(self.receive(b, 6)[0], 6)
        g.put(self.CONTROL, "<Qiii", 20, 1, 1, 1)
        self.assertEqual(g.network.sendmsg(a, self.MESSAGE, 0), -95)
        self.assertEqual(self.receive(b, 2)[0], -11)

    def test_duplicate_fork_and_close(self):
        g = self.guest
        a, b = self.pair(O_NONBLOCK | O_CLOEXEC)
        alias = g.dup(b)
        self.assertFalse(g.files[alias].cloexec)
        self.assertEqual(g.fcntl(b, 4, 0), 0)
        self.assertFalse(g.fcntl(alias, 3, 0) & O_NONBLOCK)
        with self.assertRaises(SocketWait) as blocked:
            self.receive(alias, 20)
        self.assertFalse(blocked.exception.ready(g.files))
        self.assertEqual(self.send(a, b"next"), 4)
        self.assertTrue(blocked.exception.ready(g.files))
        self.assertEqual(blocked.exception.resume(), 4)
        g.thread.context = g.uc.context_save()
        child = g.processes[g.fork(17, 0)]
        self.assertEqual(g.close(b), 0)
        self.assertEqual(g.close(alias), 0)
        self.assertEqual(child.close(alias), 0)
        self.assertEqual(self.send(a, b"x"), 1)
        self.assertEqual(child.recvfrom(b, self.DEST, 1, 0, 0, 0), 1)
        self.assertEqual(child.uc.mem_read(self.DEST, 1), b"x")
        self.assertEqual(child.close(b), 0)
        self.assertEqual(self.receive(a, 5), (0, b""))
        self.assertEqual(self.poll(a, 0), 16)

    def test_shutdown_and_backpressure(self):
        g = self.guest
        a, b = self.pair()
        self.assertEqual(self.send(a, b"Q"), 1)
        self.assertEqual(g.network.shutdown(a, 1), 0)
        self.assertEqual(self.receive(b, 3), (1, b"Q"))
        self.assertEqual(self.receive(b, 3), (0, b""))
        self.assertEqual(self.send(a, b"X", 0x4000), -32)
        self.assertEqual(self.poll(b, 0x2005) & 0x2001, 0x2001)
        self.assertEqual(self.send(b, b"back"), 4)
        self.assertEqual(self.receive(a, 8), (4, b"back"))
        self.assertEqual(g.network.shutdown(b, 1), 0)
        self.assertEqual(self.poll(a, 0), 16)

        a, b = self.pair(0)
        self.set_option(a, 7, 4096)
        payload = b"Z" * 4000
        for _ in range(2):
            self.assertEqual(self.send(a, payload), len(payload))
        self.assertEqual(self.send(a, payload, 0x40), -11)
        self.assertEqual(self.send(a, b"Z" * 8192, 0x40), -90)
        with self.assertRaises(SocketWait) as blocked:
            self.send(a, payload)
        self.assertFalse(blocked.exception.ready(g.files))
        self.assertEqual(self.receive(b, 4000), (4000, payload))
        self.assertTrue(blocked.exception.ready(g.files))
        self.assertEqual(blocked.exception.resume(), 4000)
        self.assertEqual(g.close(b), 0)
        self.assertEqual(self.poll(a, 0), 16 | 8)
        self.assertEqual(self.option(a, 4), struct.pack("<i", 104))
        self.assertEqual(self.poll(a, 0), 16)

    def test_aggregate_capacity_and_bad_addresses(self):
        g = self.guest
        initial = len(g.files)
        self.assertEqual(g.invoke(g.socketpair, 1, 5, 0, 0xffff00000000), -14)
        self.assertEqual(len(g.files), initial)
        a, b = self.pair()
        c, d = self.pair()
        g.seqpacket_budget.limit = 512
        self.assertEqual(self.send(a, b"1" * 96), 96)
        self.assertEqual(self.send(c, b"2" * 96), -11)
        self.assertEqual(self.receive(b, 96), (96, b"1" * 96))
        self.assertEqual(self.send(c, b"2" * 96), 96)
        self.assertEqual(g.recvfrom(d, 0xffff00000000, 96, 0, 0, 0), -14)
        g.uc.mem_protect(self.PAYLOAD, 4096, UC_PROT_READ)
        self.assertEqual(g.recvfrom(d, self.PAYLOAD, 96, 0, 0, 0), -14)
        self.assertEqual(self.receive(d, 96), (96, b"2" * 96))
        self.assertEqual(g.seqpacket_budget.used, 0)

    def test_graphics_handshake_and_regular_socket(self):
        g = self.guest
        g.graphics = lambda *args: 0
        g.uc.mem_write(self.PAYLOAD, b"agenticos-frame\0")
        memory = g.memfd_create(self.PAYLOAD, 1)
        self.assertGreaterEqual(memory, 0)
        self.assertEqual(g.ftruncate(memory, 4096), 0)
        self.assertGreater(g.mmap(0, 4096, 3, 1, memory, 0), 0)
        a, b = self.pair(O_CLOEXEC)
        self.assertIsInstance(g.files[a].device, GraphicsSocket)
        self.assertEqual(g.files[b].path, "graphics-worker")
        self.assertGreater(g.clone(17, 0, 0, 0, 0), 0)
        c, d = self.pair()
        self.assertIsInstance(g.files[c].device, SeqPacket)
        self.assertEqual(self.send(c, b"regular"), 7)
        self.assertEqual(self.receive(d, 9), (7, b"regular"))
        g.uc.mem_write(self.PAYLOAD, b"/opt/agenticos/graphics/vulkan-musl\0")
        self.assertEqual(g.access(-100, self.PAYLOAD, 1), 0)
        a, b = self.pair(O_CLOEXEC)
        self.assertIsInstance(g.files[a].device, GraphicsSocket)


if __name__ == "__main__":
    unittest.main()
