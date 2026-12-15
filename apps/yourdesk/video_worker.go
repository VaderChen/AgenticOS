package main

import (
	"bytes"
	"context"
	"encoding/binary"
	"io"
	"os"
	"os/exec"
	"runtime"
	"syscall"
	"time"
	"unsafe"
	"yourdesk/internal/video"
)

// 每個接收端沿用一個解碼程序。只有完整收到像素後才把影格交給桌面。
type videoWorker struct {
	hevc          bool
	device        *os.File
	cmd           *exec.Cmd
	input, output *os.File
	disabled      bool
	pixels        []byte
}

func (j *videoWorker) close() {
	if j.device != nil {
		j.device.Close()
	}
	if j.cmd != nil {
		j.input.Close()
		j.output.Close()
		j.cmd.Process.Kill()
		j.cmd.Wait()
	}
	*j = videoWorker{disabled: true}
}

func (j *videoWorker) start(path string, args ...string) bool {
	in, r, err := os.Pipe()
	if err != nil {
		return false
	}
	defer in.Close()
	out, w, err := os.Pipe()
	if err != nil {
		r.Close()
		return false
	}
	defer w.Close()
	cmd := exec.Command(path, args...)
	cmd.Stdin, cmd.Stdout = in, w
	if cmd.Start() != nil {
		r.Close()
		out.Close()
		return false
	}
	j.cmd, j.input, j.output = cmd, r, out
	return true
}

const videoHelper = "/usr/local/libexec/agenticos-yourdesk-video"

// Apple 客體的驅動在開啟時檢查硬解能力。每條連線持有自己的參考幀。
func (j *videoWorker) supportsVideo(ctx context.Context, hevc bool) bool {
	j.hevc = hevc
	codec := "h264"
	if hevc {
		codec = "hevc"
	}
	if runtime.GOARCH == "arm64" {
		if file, err := os.OpenFile("/dev/agenticos-"+codec, os.O_RDWR, 0); err == nil {
			j.device = file
			return true
		}
	}

	ctx, cancel := context.WithTimeout(ctx, time.Second)
	defer cancel()
	return exec.CommandContext(ctx, videoHelper, "--probe-"+codec).Run() == nil
}

func (j *videoWorker) appleDecode(data []byte, w, h uint32, key bool) ([]byte, uint32) {
	if len(data) == 0 || len(data) > maxJPEG || w == 0 || h == 0 || w > maxWidth || h > maxHeight {
		return nil, 0
	}
	size := int(w*h) * 4
	if cap(j.pixels) < size {
		j.pixels = make([]byte, size)
	}
	j.pixels = j.pixels[:size]
	var flags uint32
	if key {
		flags = 1
	}
	if j.appleTransfer(data, w, h, flags) != 0 {
		return nil, 0
	}
	return j.pixels, 3
}

func (j *videoWorker) appleTransfer(data []byte, w, h, flags uint32) int {
	var pins runtime.Pinner
	pins.Pin(&data[0])
	pins.Pin(&j.pixels[0])
	defer pins.Unpin()
	// _IOW('V',1,32)，指標只在同步呼叫期間有效。
	request := struct {
		Source, Destination        uint64
		Length, Width, Height, Key uint32
	}{
		Source: uint64(uintptr(unsafe.Pointer(&data[0]))), Destination: uint64(uintptr(unsafe.Pointer(&j.pixels[0]))),
		Length: uint32(len(data)), Width: w, Height: h,
	}
	request.Key = flags
	result, _, err := syscall.Syscall(syscall.SYS_IOCTL, j.device.Fd(), 0x40205601, uintptr(unsafe.Pointer(&request)))
	runtime.KeepAlive(j.device)
	if err != 0 || result > maxJPEG {
		return -1
	}
	return int(result)
}

func (j *videoWorker) exchange(data []byte, header [3]uint32, args ...string) bool {
	if j.disabled {
		return false
	}
	deadline := time.Now().Add(600 * time.Millisecond)
	if j.cmd == nil {
		if !j.start(videoHelper, args...) {
			return false
		}
		deadline = time.Now().Add(2 * time.Second)
	}
	if j.input.SetWriteDeadline(deadline) != nil || j.output.SetReadDeadline(deadline) != nil ||
		binary.Write(j.input, binary.LittleEndian, header) != nil {
		return false
	}
	_, err := j.input.Write(data)
	return err == nil
}

func (j *videoWorker) receive(n int) []byte {
	if cap(j.pixels) < n {
		j.pixels = make([]byte, n)
	}
	if _, err := io.ReadFull(j.output, j.pixels[:n]); err != nil {
		return nil
	}
	return j.pixels[:n]
}

func (j *videoWorker) decode(frame []byte, width, height uint32, h264 bool) ([]byte, uint32) {
	if j.disabled || (!h264 && width*height < 512*512) {
		return nil, 0
	}
	var args []string
	if h264 {
		args = []string{"--decode-h264"}
		if j.hevc {
			args[0] = "--decode-hevc"
		}
	}
	var backend uint32
	if j.exchange(frame, [3]uint32{uint32(len(frame)), width, height}, args...) &&
		binary.Read(j.output, binary.LittleEndian, &backend) == nil && backend <= 2 && (h264 || backend != 0) {
		if pixels := j.receive(int(width) * int(height) * 4); pixels != nil {
			return pixels, backend
		}
	}
	j.close()
	return nil, 0
}

type videoEncoder struct {
	videoWorker
	vps, sps, pps []byte
	gop           uint32
	force         bool
}

// 原生 YourDesk 在每個存取單元前保留 SPS、PPS，NAL 長度為大端序。
func (e *videoEncoder) pack(data []byte) ([]byte, bool) {
	var slices [][]byte
	marker := []byte{0, 0, 1}
	i := bytes.Index(data, marker)
	if i < 0 || i > 1 {
		return nil, false
	}
	data = data[i+3:]
	key, picture := false, false
	for count := 0; len(data) > 0; count++ {
		if count >= 4094 {
			return nil, false
		}
		end := bytes.Index(data, marker)
		nal := data
		if end >= 0 {
			nal = data[:end]
			data = data[end+3:]
		} else {
			data = nil
		}
		nal = bytes.TrimRight(nal, "\x00")
		if len(nal) == 0 || nal[0]&0x80 != 0 {
			return nil, false
		}
		if e.hevc {
			if len(nal) < 2 || nal[1]&7 == 0 {
				return nil, false
			}
			kind := (nal[0] >> 1) & 63
			switch kind {
			case 32:
				e.vps = bytes.Clone(nal)
				continue
			case 33:
				e.sps = bytes.Clone(nal)
				continue
			case 34:
				e.pps = bytes.Clone(nal)
				continue
			}
			picture = picture || kind <= 31
			key = key || kind >= 16 && kind <= 21
		} else {
			switch nal[0] & 31 {
			case 7:
				e.sps = bytes.Clone(nal)
				continue
			case 8:
				e.pps = bytes.Clone(nal)
				continue
			case 5:
				key = true
				picture = true
			case 1:
				picture = true
			}
		}
		slices = append(slices, nal)
	}
	if !picture || len(e.sps) == 0 || len(e.pps) == 0 {
		return nil, false
	}
	sets := [][]byte{e.sps, e.pps}
	if e.hevc {
		if len(e.vps) == 0 {
			return nil, false
		}
		sets = [][]byte{e.vps, e.sps, e.pps}
	}
	if len(sets)+len(slices) > 4096 {
		return nil, false
	}
	out := []byte{byte(len(sets))}
	for _, nal := range append(sets, slices...) {
		if len(out)+4+len(nal) > maxJPEG {
			return nil, false
		}
		out = binary.BigEndian.AppendUint32(out, uint32(len(nal)))
		out = append(out, nal...)
	}
	return out, key
}

func annexB(wire []byte) ([]byte, bool) { return videoAnnexB(wire, false) }
func videoAnnexB(wire []byte, hevc bool) ([]byte, bool) {
	count := byte(2)
	if hevc {
		count = 3
	}
	if len(wire) < 1 || wire[0] != count || len(wire) > maxJPEG {
		return nil, false
	}
	data := bytes.Clone(wire[1:])
	key, picture := false, false
	for rest, i := data, 0; len(rest) > 0; i++ {
		if i >= 4096 || len(rest) < 5 {
			return nil, false
		}
		n := int(binary.BigEndian.Uint32(rest))
		if n < 1 || n > len(rest)-4 || rest[4]&128 != 0 {
			return nil, false
		}
		if hevc {
			if n < 2 || rest[5]&7 == 0 {
				return nil, false
			}
			kind := (rest[4] >> 1) & 63
			if (i < 3 && kind != byte(32+i)) || (i >= 3 && kind >= 32 && kind <= 34) {
				return nil, false
			}
			key = key || kind >= 16 && kind <= 21
			picture = picture || kind <= 31
		} else {
			kind := rest[4] & 31
			if (i == 0 && kind != 7) || (i == 1 && kind != 8) {
				return nil, false
			}
			key = key || kind == 5
			picture = picture || kind == 1 || kind == 5
		}
		binary.BigEndian.PutUint32(rest, 1)
		rest = rest[n+4:]
	}
	if !picture {
		return nil, false
	}
	return data, key
}

func (e *videoEncoder) encode(rgb []byte, w, h uint16) ([]byte, bool, uint32) {
	options := uint32(0)
	if e.force {
		options |= 1
	}
	if e.gop == 10 {
		options |= 2
	}
	codec := "--encode-h264"
	if e.hevc {
		codec = "--encode-hevc"
	}
	if runtime.GOARCH == "arm64" && e.device == nil && e.cmd == nil {
		e.device, _ = os.OpenFile("/dev/agenticos-"+codec[2:], os.O_RDWR, 0)
	}
	if e.device != nil {
		if len(rgb) != int(w)*int(h)*3 || len(rgb) == 0 {
			e.close()
			return nil, false, 0
		}
		if len(e.pixels) != maxJPEG {
			e.pixels = make([]byte, maxJPEG)
		}
		if n := e.appleTransfer(rgb, uint32(w), uint32(h), options); n > 0 {
			wire := e.pixels[:n]
			kind := video.WireH264
			if e.hevc {
				kind = video.WireHEVC
			}
			key, err := video.IsKeyframe(kind, wire)
			if err == nil && (!e.force || key) {
				return wire, key, 3
			}
		}
		e.close()
		return nil, false, 0
	}
	var reply [2]uint32
	if e.exchange(rgb, [3]uint32{options, uint32(w), uint32(h)}, codec) &&
		binary.Read(e.output, binary.LittleEndian, &reply) == nil && reply[0] <= 2 && reply[1] > 0 && reply[1] <= maxJPEG {
		wire, key := e.pack(e.receive(int(reply[1])))
		if wire != nil && (!e.force || key) {
			return wire, key, reply[0]
		}
	}
	e.close()
	return nil, false, 0
}
