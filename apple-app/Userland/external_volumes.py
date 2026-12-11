"""把 Apple 已授權的目錄掛入 Linux 客體，所有外部檔案操作均以開啟的目錄為基準。"""
import errno
import os
import stat
from contextlib import contextmanager
from itertools import count


DIRECTORY = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC
MOUNT_TABLES = ("/proc/self/mounts", "/proc/mounts", "/proc/self/mountinfo")


class ExternalVolumes:
    def __init__(self):
        self.by_path = {}
        self.ids = count(2)
        self.generation = 0

    def attach(self, token, host, label, local_media):
        if not label or label in (".", "..") or "/" in label or any(ord(c) < 32 for c in label):
            raise OSError(errno.EINVAL, "volume name")
        fd = os.open(host, DIRECTORY)
        try:
            info = os.fstat(fd)
            if any(os.path.samestat(info, os.fstat(v.fd)) or v.token == token for v in self.by_path.values()):
                raise OSError(errno.EEXIST, "volume")
            local_media.mkdir(exist_ok=True)
            path = "/media/" + label
            for suffix in count(2):
                if path not in self.by_path and not os.path.lexists(local_media / path.split("/")[-1]):
                    break
                path = f"/media/{label} ({suffix})"
            self.by_path[path] = Volume(token, fd, next(self.ids))
        except BaseException:
            os.close(fd)
            raise
        self.generation += 1
        return path

    def detach(self, token):
        for path, volume in self.by_path.items():
            if volume.token == token:
                os.close(volume.fd)
                volume.fd = -1
                del self.by_path[path]
                self.generation += 1
                return

    def close(self):
        for volume in list(self.by_path.values()):
            self.detach(volume.token)

    def lookup(self, path):
        if path.startswith("/media/"):
            return self.by_path.get("/".join(path.split("/", 3)[:3]))
        return None

    def table(self, path):
        if path not in MOUNT_TABLES:
            return None
        info = path == "/proc/self/mountinfo"
        rows = ["1 0 0:1 / / rw - rootfs rootfs rw" if info else "rootfs / rootfs rw 0 0"]
        for target, volume in self.by_path.items():
            target = target.replace("\\", "\\134").replace(" ", "\\040")
            mode = "ro" if volume.read_only else "rw"
            rows.append(f"{volume.id} 1 0:{volume.id} / {target} {mode} - applefs applefs {mode}" if info
                        else f"applefs {target} applefs {mode} 0 0")
        return ("\n".join(rows) + "\n").encode()


class Volume:
    def __init__(self, token, fd, mount_id):
        self.token, self.fd, self.id = token, fd, mount_id
        self.read_only = bool(os.fstatvfs(fd).f_flag & os.ST_RDONLY)

    @contextmanager
    def parent(self, path):
        # 逐層固定目錄，拒絕追蹤連結，避免客體藉由換名或連結走出使用者選取的範圍。
        parts = path.split("/")[3:]
        if any(part in ("", ".", "..") for part in parts):
            raise OSError(errno.EINVAL, "volume path")
        fd = os.dup(self.fd)
        try:
            for part in parts[:-1]:
                child = os.open(part, DIRECTORY, dir_fd=fd)
                os.close(fd)
                fd = child
            yield fd, parts[-1] if parts else "."
        finally:
            os.close(fd)

    def stat(self, path, follow=True):
        with self.parent(path) as (fd, name):
            info = os.stat(name, dir_fd=fd, follow_symlinks=False)
            if follow and stat.S_ISLNK(info.st_mode):
                raise OSError(errno.ELOOP, "volume symlink")
            return info
