#!/bin/sh
# 僅作為隔離測試機的 init，搭配 BusyBox、/bin/monitor、四顆 CPU 及 psi=1。
[ "$$" = 1 ] && [ -x /bin/monitor ] || exit 1
export PATH=/bin
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs devtmpfs /dev
mkdir /cg
mount -t cgroup2 none /cg
echo +cpu >/cg/cgroup.subtree_control
mkdir /cg/test
echo $$ >/cg/test/cgroup.procs
monitor pressure --json
echo "20000 100000" >/cg/test/cpu.max
(while :;do :;done) &
pid=$!
sleep 17
echo "max 100000" >/cg/test/cpu.max
cat /cg/test/cpu.pressure
monitor pressure --json
kill -9 "$pid"
# 配額已解除，等候十秒平均從高壓、部分恢復到完全恢復。
sleep 7
monitor pressure --json
sleep 8
monitor pressure --json
sleep 12
monitor pressure --json
echo DONE
poweroff -f
