package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/binary"
	"errors"
	"image"
	"image/jpeg"
	"io"
	"math"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"time"
	"unicode/utf8"

	"yourdesk/internal/deviceid"
	"yourdesk/internal/eventqueue"
	"yourdesk/internal/p2p"
	"yourdesk/internal/rawkey"
	"yourdesk/internal/security"
	"yourdesk/internal/signaling"
)

const sharePacketBytes = 8
const pairingBytes = 25 // 24 個隨機 Base32 字元與結尾的 NUL。

// Host 只和原生桌面交換擷取結果與輸入事件。網路端使用 YourDesk 的 WebRTC 工作階段。
type desktopHost struct {
	input  io.Reader
	output io.Writer
}

func (desktop desktopHost) write(kind, flags byte, x, y uint16) error {
	var message [sharePacketBytes]byte
	message[0], message[1] = kind, flags
	binary.LittleEndian.PutUint16(message[2:], x)
	binary.LittleEndian.PutUint16(message[4:], y)
	_, err := desktop.output.Write(message[:])
	return err
}

type hostStream struct {
	caps              uint32
	clip, desktopClip bool

	encoder       videoEncoder
	lastEncoder   byte
	mode          string
	width, height uint16
	sequence      uint64
	rgb, rgba     []byte
	encoded       bytes.Buffer
}

var keyScans = map[string]uint16{
	"esc": 1, "return": 28, "ctrl": 29, "command": 125, "super": 125, "win": 125, " ": 57,
	"up": 103, "left": 105, "right": 106, "down": 108, "numlock": 69, "scrolllock": 70, "printscreen": 99,
	"escape": 1, "backspace": 14, "tab": 15, "enter": 28, "control": 29, "shift": 42,
	"alt": 56, "space": 57, "home": 102, "arrowup": 103, "pageup": 104,
	"arrowleft": 105, "arrowright": 106, "end": 107, "arrowdown": 108, "pagedown": 109,
	"insert": 110, "delete": 111, "meta": 125, "capslock": 58, "f11": 87, "f12": 88,
	"[": 26, "]": 27, "-": 12, "=": 13, ";": 39, "'": 40, "`": 41,
	"\\": 43, ",": 51, ".": 52, "/": 53,
}

func localScan(key string) uint16 {
	key = strings.ToLower(key)
	if scan := keyScans[key]; scan != 0 {
		return scan
	}
	if len(key) == 1 {
		for _, row := range []struct {
			start uint16
			keys  string
		}{
			{2, "1234567890"}, {16, "qwertyuiop"}, {30, "asdfghjkl"}, {44, "zxcvbnm"},
		} {
			if offset := strings.IndexByte(row.keys, key[0]); offset >= 0 {
				return row.start + uint16(offset)
			}
		}
	}
	if len(key) == 2 && key[0] == 'f' && key[1] >= '1' && key[1] <= '9' {
		return 59 + uint16(key[1]-'1')
	}
	if key == "f10" {
		return 68
	}
	return 0
}

// 原版 SDK 以 PC 掃描碼表示 Windows 鍵，擴充鍵必須另轉成桌面使用的 Linux 鍵碼。
func rawScan(event rawkey.Event) uint16 {
	if event.Platform != "darwin" && event.Platform != "windows" || rawkey.Name(event.Platform, event.Code) == "" {
		return 0
	}
	code, err := rawkey.TranslateEvent(event, "windows")
	if err != nil {
		return 0
	}
	switch {
	case code >= 1 && code <= 83 && code != 69, code == 86, code == 87, code == 88:
		return uint16(code)
	}
	return extendedScans[code]
}

var extendedScans = map[int]uint16{
	69: 119, 89: 117,
	100: 183, 101: 184, 102: 185, 103: 186, 104: 187, 105: 188,
	106: 189, 107: 190, 108: 191, 109: 192, 110: 193, 118: 194,
	284: 96, 285: 97, 309: 98, 311: 99, 312: 100, 325: 69, 327: 102, 328: 103, 329: 104, 331: 105, 333: 106, 335: 107, 336: 108, 337: 109, 338: 110, 339: 111, 347: 125, 348: 126, 349: 127}

// 反向查表共用相同對應，避免兩端掃描碼漂移。
var pcScans = func() [256]int {
	var table [256]int
	for code := 1; code <= 511; code++ {
		if scan := rawScan(rawkey.Event{Platform: "windows", Code: code}); scan != 0 {
			table[scan] = code
		}
	}
	return table
}()

func (input *hostInput) rawKey(desktop desktopHost, event rawkey.Event) error {
	scan := rawScan(event)
	if scan == 0 {
		return nil
	}
	// 同步修飾鍵快照，補上切換焦點時遺漏的按下或放開。
	mods := rawkey.TargetModifiers(event, "windows")
	for bit, pair := range [4][2]uint16{{42, 54}, {29, 97}, {56, 100}, {125, 126}} {
		if scan == pair[0] || scan == pair[1] {
			continue
		}
		if mods&(1<<bit) == 0 {
			for _, k := range pair {
				if input.held[k] {
					if err := desktop.write('K', 0, k, 0); err != nil {
						return err
					}
					input.held[k] = false
				}
			}
		} else if !input.held[pair[0]] && !input.held[pair[1]] {
			if err := desktop.write('K', 1, pair[0], 0); err != nil {
				return err
			}
			input.held[pair[0]] = true
		}
	}
	var down byte
	if event.Down {
		down = 1
	}
	input.held[scan] = event.Down
	return desktop.write('K', down, scan, 0)
}

type hostInput struct {
	held     [195]bool
	x, y     uint16
	buttons  byte
	position bool
}

func (input *hostInput) forward(desktop desktopHost, stream *hostStream, event p2p.Control) error {
	if stream.width == 0 || stream.height == 0 {
		return nil
	}
	switch event.Type {
	case "raw-key-reset":
		*input = hostInput{}
		return desktop.write('R', 0, 0, 0)
	case "clipboard-text":
		if validClipboard(event.Clipboard) {
			if err := desktop.write('C', 0, uint16(len(event.Clipboard)), 0); err != nil {
				return err
			}
			_, err := desktop.output.Write(event.Clipboard)
			return err
		}
	case "raw-key":
		if event.RawKey != nil && event.RawKey.Reset {
			*input = hostInput{}
			return desktop.write('R', 0, 0, 0)
		}
		if event.RawKey != nil && !event.RawKey.Reset {
			return input.rawKey(desktop, *event.RawKey)
		}
	case "key":
		if scan := localScan(rawkey.LegacyKey(event.Platform, "windows", event.Key, event.DisableMapping)); scan != 0 {
			var down byte
			if event.Down {
				down = 1
			}
			return desktop.write('K', down, scan, 0)
		}
	case "move", "button":
		if math.IsNaN(event.X) || math.IsNaN(event.Y) || event.X < 0 || event.Y < 0 || event.X > 1 || event.Y > 1 {
			return nil
		}
		x, y := uint16(math.Round(event.X*float64(stream.width-1))), uint16(math.Round(event.Y*float64(stream.height-1)))
		buttons := input.buttons
		if event.Type == "button" {
			var bit byte
			switch event.Button {
			case 1:
				bit = 1
			case 2:
				bit = 4
			default:
				return nil
			}
			if event.Down {
				buttons |= bit
			} else {
				buttons &^= bit
			}
		}
		if input.position && x == input.x && y == input.y && buttons == input.buttons {
			return nil
		}
		input.x, input.y, input.buttons, input.position = x, y, buttons, true
		return desktop.write('P', buttons, x, y)
	case "wheel":
		if event.Delta == 0 || math.IsNaN(event.Delta) {
			return nil
		}
		wheel := byte(8)
		if event.Delta < 0 {
			wheel = 16
		}
		if err := desktop.write('P', input.buttons|wheel, input.x, input.y); err != nil {
			return err
		}
		return desktop.write('P', input.buttons, input.x, input.y)
	}
	return nil
}

func frameWord(data []byte, offset int) uint16 {
	return binary.LittleEndian.Uint16(data[offset:])
}

// 視訊編碼器需要完整影格。桌面只送變動區域時，依序覆寫上次的 RGB 底圖。
// 桌面座標已套用旋轉，列距仍是整張畫面的寬度。
func (stream *hostStream) updateVideo(input io.Reader, count byte) error {
	stride := int(stream.width) * 3
	if len(stream.rgb) != stride*int(stream.height) || count == 0 || count > 16 {
		return errors.New("視訊底圖或區塊數無效")
	}
	var rect [sharePacketBytes]byte
	for i := byte(0); i < count; i++ {
		if _, err := io.ReadFull(input, rect[:]); err != nil {
			return err
		}
		x, y := int(frameWord(rect[:], 0)), int(frameWord(rect[:], 2))
		w, h := int(frameWord(rect[:], 4)), int(frameWord(rect[:], 6))
		if w == 0 || h == 0 || x+w > int(stream.width) || y+h > int(stream.height) {
			return errors.New("視訊更新區塊超出範圍")
		}
		offset := y*stride + x*3
		size := w * 3
		if size == stride {
			size *= h
			h = 1
		}
		for row := 0; row < h; row++ {
			if _, err := io.ReadFull(input, stream.rgb[offset:offset+size]); err != nil {
				return err
			}
			offset += stride
		}
	}
	return nil
}

func (stream *hostStream) sendRect(desktop desktopHost, peer *p2p.Peer, x, y, w, h uint16, full bool) error {
	if w == 0 || h == 0 || uint32(x)+uint32(w) > uint32(stream.width) || uint32(y)+uint32(h) > uint32(stream.height) {
		return errors.New("桌面擷取區塊超出範圍")
	}
	count := int(w) * int(h)
	if cap(stream.rgb) < count*3 {
		stream.rgb = make([]byte, count*3)
	} else {
		stream.rgb = stream.rgb[:count*3]
	}
	if _, err := io.ReadFull(desktop.input, stream.rgb); err != nil {
		return err
	}
	return stream.sendRGB(peer, x, y, w, h, full)
}

func (stream *hostStream) sendRGB(peer *p2p.Peer, x, y, w, h uint16, full bool) error {
	count := int(w) * int(h)
	if full && stream.encoder.gop != 0 && !stream.encoder.disabled && (w|h)&1 == 0 {
		triedHEVC := stream.encoder.hevc
		payload, idr, backend := stream.encoder.encode(stream.rgb, w, h)
		if payload == nil && triedHEVC && stream.caps&512 != 0 {
			gop := stream.encoder.gop
			stream.encoder.close()
			stream.encoder = videoEncoder{gop: gop, force: true}
			payload, idr, backend = stream.encoder.encode(stream.rgb, w, h)
		}
		if payload != nil {
			codec := byte(1)
			if stream.encoder.hevc {
				codec = 2
			}
			previous := stream.lastEncoder
			stream.lastEncoder = byte(2 + backend)
			if codec == 2 {
				stream.lastEncoder += 3
			}
			if backend == 3 {
				stream.lastEncoder = 7 + codec
			}
			mode := "hardware"
			if backend == 0 {
				mode = "software"
			}
			if stream.mode != mode || previous != stream.lastEncoder {
				if peer.SendControl(p2p.Control{Type: "video-status", VideoCodec: codec, EncodingMode: mode}) == nil {
					stream.mode = mode
				}
			}
			stream.sequence++
			if peer.SendFrameChecked(p2p.Frame{Sequence: stream.sequence, Width: uint32(w), Height: uint32(h), Codec: codec, Keyframe: idr, JPEG: payload}) != nil {
				return p2p.ErrFrameDropped
			}
			return nil
		}
	}
	stream.lastEncoder = 1
	if stream.mode != "" {
		if peer.SendControl(p2p.Control{Type: "video-status", EncodingMode: "software"}) == nil {
			stream.mode = ""
		}
	}
	if cap(stream.rgba) < count*4 {
		stream.rgba = make([]byte, count*4)
	} else {
		stream.rgba = stream.rgba[:count*4]
	}
	for p := 0; p < count; p++ {
		i, o := p*3, p*4
		stream.rgba[o], stream.rgba[o+1], stream.rgba[o+2], stream.rgba[o+3] = stream.rgb[i], stream.rgb[i+1], stream.rgb[i+2], 255
	}
	image := &image.RGBA{Pix: stream.rgba, Stride: int(w) * 4, Rect: image.Rect(0, 0, int(w), int(h))}
	stream.encoded.Reset()
	if err := jpeg.Encode(&stream.encoded, image, &jpeg.Options{Quality: 73}); err != nil {
		return err
	}
	stream.sequence++
	if err := peer.SendFrameChecked(p2p.Frame{
		Sequence: stream.sequence, Width: uint32(stream.width), Height: uint32(stream.height),
		X: uint32(x), Y: uint32(y), Keyframe: full, JPEG: stream.encoded.Bytes(),
	}); err != nil {
		return p2p.ErrFrameDropped
	}
	return nil
}

func (stream *hostStream) sendVideoFrame(peer *p2p.Peer) (bool, error) {
	err := stream.sendRGB(peer, 0, 0, stream.width, stream.height, true)
	if errors.Is(err, p2p.ErrFrameDropped) {
		return true, nil
	}
	return false, err
}

func (stream *hostStream) capture(desktop desktopHost, peer *p2p.Peer, full bool) (bool, error) {
	var request [sharePacketBytes]byte
	request[0], request[1], request[3] = 'F', 1, stream.lastEncoder
	// 先透過擷取標頭探測本機桌面，舊版會忽略保留欄位。
	if !stream.desktopClip {
		request[6] = 2
	} else if stream.clip {
		request[6] = 1
	}
	video := stream.encoder.gop != 0 && !stream.encoder.disabled
	if video {
		if stream.lastEncoder < 2 {
			request[1] = 0
		}
		stream.encoder.force = full
	}
	// 關鍵幀重建的是遠端解碼器的參考畫面。只要本地仍有完整底圖，
	// 先套用最新變動即可，不必同步讀回整張掃描緩衝區。
	reuse := video && request[1] == 1
	if full && !reuse {
		request[2] = 1
	}
	if _, err := desktop.output.Write(request[:]); err != nil {
		return false, err
	}
	var header [sharePacketBytes]byte
	if _, err := io.ReadFull(desktop.input, header[:]); err != nil {
		return false, err
	}
	if request[6] == 2 {
		stream.desktopClip = header[7] == 128
	}
	if n := frameWord(header[:], 6); request[6] == 1 && n > 0 {
		data, err := readClipboard(desktop.input, uint32(n))
		if err != nil {
			return false, err
		}
		if validClipboard(data) {
			if err := peer.SendControl(p2p.Control{Type: "clipboard-text", Clipboard: data}); err != nil {
				return false, err
			}
		}
	}
	width, height := frameWord(header[:], 2), frameWord(header[:], 4)
	if width == 0 || height == 0 || width > maxWidth || height > maxHeight {
		return false, errors.New("分享畫面的解析度不受支援")
	}
	if (header[0] == 'D' || (header[0] == 'N' && reuse)) && video && (!reuse || width != stream.width || height != stream.height || len(stream.rgb) != int(width)*int(height)*3) {
		return false, errors.New("缺少相同尺寸的視訊底圖")
	}
	stream.width, stream.height = width, height
	var rect [sharePacketBytes]byte
	switch header[0] {
	case 'N':
		if !full || !reuse {
			return false, nil
		}
		return stream.sendVideoFrame(peer)
	case 'F':
		err := stream.sendRect(desktop, peer, 0, 0, width, height, true)
		if errors.Is(err, p2p.ErrFrameDropped) {
			return true, nil
		}
		return false, err
	case 'D':
		if video {
			if err := stream.updateVideo(desktop.input, header[1]); err != nil {
				return false, err
			}
			return stream.sendVideoFrame(peer)
		}
		if header[1] == 0 || header[1] > 16 {
			return false, errors.New("分享畫面區塊數無效")
		}
		force := false
		for n := byte(0); n < header[1]; n++ {
			if _, err := io.ReadFull(desktop.input, rect[:]); err != nil {
				return false, err
			}
			err := stream.sendRect(desktop, peer, frameWord(rect[:], 0), frameWord(rect[:], 2), frameWord(rect[:], 4), frameWord(rect[:], 6), false)
			if errors.Is(err, p2p.ErrFrameDropped) {
				force = true
			} else if err != nil {
				return false, err
			}
		}
		return force, nil
	default:
		return false, errors.New("分享畫面回應無效")
	}
}

// 以擷取開始時間計算下一次請求。耗時過長時不補送過期的請求。
type capturePacer struct {
	last, activeUntil, limitedUntil time.Time
	idle                            bool
}

const fastInterval = time.Second / 30
const normalInterval = time.Second / 15

func (p *capturePacer) next(start, end time.Time, changed, video, dropped bool) time.Duration {
	p.last = start
	if changed {
		p.activeUntil = end.Add(500 * time.Millisecond)
	}
	// 啟動硬體編碼器或一次較慢的擷取已由本幀耗時扣抵，只有傳輸壅塞才延長節流。
	if dropped {
		p.limitedUntil = end.Add(time.Second)
	}
	p.idle = !end.Before(p.activeUntil)
	interval := normalInterval
	if p.idle {
		interval = time.Second / 8
	} else if video && !end.Before(p.limitedUntil) {
		interval = fastInterval
	}
	return max(time.Millisecond, interval-end.Sub(start))
}

// 閒置後第一筆輸入提早喚醒。連續滑鼠事件不能反覆延後計時器。
func (p *capturePacer) wake(now time.Time) (time.Duration, bool) {
	if !p.idle {
		return 0, false
	}
	p.idle = false
	p.activeUntil = now.Add(500 * time.Millisecond)
	return max(time.Millisecond, normalInterval-now.Sub(p.last)), true
}

func serveHost(ctx context.Context, desktop desktopHost, client *signaling.Client, waitForViewer bool) error {
	view, cancel := context.WithCancel(ctx)
	defer cancel()
	queue := eventqueue.New(256, p2p.CanCoalesceMoves)
	commands := make(chan p2p.Control)
	go func() {
		for {
			event, ok := queue.Pop(view.Done())
			if !ok {
				return
			}
			select {
			case commands <- event:
			case <-view.Done():
				return
			}
		}
	}()
	// 訊號模式需等待使用者輸入 ID，直連則已經有人連入。
	var setup context.Context
	var stopSetup context.CancelFunc
	if waitForViewer {
		setup, stopSetup = context.WithCancel(view)
	} else {
		setup, stopSetup = context.WithTimeout(view, 20*time.Second)
	}
	defer stopSetup()
	var negotiated atomic.Uint32
	var clipRemote atomic.Bool
	peer, err := p2p.NewHost(setup, client, func(event p2p.Control) {
		switch event.Type {
		case "clipboard-capabilities":
			clipRemote.Store(true)
		case "video-capabilities":
			var gop uint32
			if bytes.IndexByte(event.Codecs, 1) >= 0 || bytes.IndexByte(event.Codecs, 2) >= 0 {
				gop = 1
				if event.KeyframeInterval == 10 {
					gop = 10
				}
			}
			if bytes.IndexByte(event.Codecs, 2) >= 0 {
				gop |= 256
			}
			if bytes.IndexByte(event.Codecs, 1) >= 0 {
				gop |= 512
			}
			negotiated.Store(gop)
		case "raw-key-reset":
			queue.Reset(event)
		case "move", "button", "wheel", "key", "raw-key", "clipboard-text":
			if event.Type == "clipboard-text" && (!clipRemote.Load() || !validClipboard(event.Clipboard)) {
				return
			}
			limit := 0
			if event.Type == "move" {
				limit = 64
			}
			if !queue.Push(event, limit) && event.Type != "move" {
				cancel()
			}
		}
	})
	if err != nil {
		return nil
	}
	defer peer.Close()
	stopSetup()
	var force atomic.Bool
	force.Store(true)
	_ = peer.RegisterCommand("video.keyframe", func(context.Context) (any, error) {
		force.Store(true)
		return map[string]bool{"requested": true}, nil
	})
	_ = peer.RegisterCommand("input.reset", func(context.Context) (any, error) {
		queue.Reset(p2p.Control{Type: "raw-key-reset"})
		return map[string]bool{"requested": true}, nil
	})
	var announce, keyboardReady bool
	var hello time.Time
	defer func() {
		if announce {
			_ = desktop.write('E', 0, 0, 0)
		}
	}()
	var stream hostStream
	defer stream.encoder.close()
	var input hostInput
	// 小區塊逐列更新，避免每一列都進行一次系統呼叫。
	desktop.input = bufio.NewReaderSize(desktop.input, 64*1024)
	var pace capturePacer
	tick := time.NewTimer(normalInterval)
	defer tick.Stop()
	connectLimit := time.NewTimer(15 * time.Second)
	defer connectLimit.Stop()
	for {
		select {
		case <-view.Done():
			return nil
		case <-peer.Done():
			return nil
		case <-connectLimit.C:
			if !announce {
				return nil
			}
		case command := <-commands:
			if announce {
				if command.Type == "clipboard-text" && !stream.desktopClip {
					continue
				}
				if delay, ok := pace.wake(time.Now()); ok {
					tick.Reset(delay)
				}
				if err := input.forward(desktop, &stream, command); err != nil {
					return err
				}
			}
		case <-tick.C:
			if !peer.Connected() {
				tick.Reset(normalInterval)
				continue
			}
			if !announce {
				if err := desktop.write('A', 0, 0, 0); err != nil {
					return err
				}
				announce = true
				connectLimit.Stop()
			}
			if stream.desktopClip && time.Since(hello) >= time.Second {
				if peer.SendControl(p2p.Control{Type: "clipboard-capabilities"}) == nil {
					hello = time.Now()
				}
			}
			stream.clip = clipRemote.Load() && !hello.IsZero()
			if !keyboardReady {
				keyboardReady = peer.SendControl(p2p.Control{Type: "keyboard-capabilities", Platform: "linux"}) == nil
			}
			if caps := negotiated.Load(); caps != stream.caps {
				stream.encoder.close()
				stream.caps = caps
				stream.encoder = videoEncoder{gop: caps & 255}
				stream.encoder.hevc = caps&256 != 0
				force.Store(true)
			}
			start, sequence := time.Now(), stream.sequence
			need, err := stream.capture(desktop, peer, force.Swap(false))
			if err != nil {
				return err
			}
			tick.Reset(pace.next(start, time.Now(), stream.sequence != sequence, stream.lastEncoder >= 2, need))
			if need {
				force.Store(true)
			}
		}
	}
}

// 預設密碼只保存 YourDesk 驗證所需的金鑰，不將原文寫入站台或透過參數傳遞。
func defaultKeyPath() (string, error) {
	root, err := os.UserConfigDir()
	if err != nil {
		return "", err
	}
	return filepath.Join(root, "YourDesk", "pairing.key"), nil
}

func defaultKey() ([]byte, error) {
	path, err := defaultKeyPath()
	if err != nil {
		return nil, err
	}
	info, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() || info.Mode().Perm()&0077 != 0 || info.Size() < 16 || info.Size() > 47 {
		return nil, errors.New("預設密碼檔案無效")
	}
	return os.ReadFile(path)
}

func setDefaultKey(input io.Reader) error {
	path, err := defaultKeyPath()
	if err != nil {
		return err
	}
	if input == nil {
		err = os.Remove(path)
		if os.IsNotExist(err) {
			return nil
		}
		return err
	}
	var data [64]byte
	defer clear(data[:])
	if _, err := io.ReadFull(input, data[:]); err != nil {
		return err
	}
	n := bytes.IndexByte(data[:], 0)
	if n < 6 || !bytes.Equal(data[n:], make([]byte, 64-n)) {
		return errors.New("密碼長度無效")
	}
	key, err := security.DecodeSecret(string(data[:n]))
	if err != nil {
		return err
	}
	defer clear(key)
	dir := filepath.Dir(path)
	if err = os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	file, err := os.CreateTemp(dir, ".pairing-*")
	if err != nil {
		return err
	}
	defer os.Remove(file.Name())
	if _, err = file.Write(key); err == nil {
		err = file.Sync()
	}
	closeErr := file.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	return os.Rename(file.Name(), path)
}

func deviceInfo(action string, input io.Reader, output io.Writer) error {
	switch action {
	case "--save-password":
		if err := setDefaultKey(input); err != nil {
			return err
		}
	case "--clear-password":
		if err := setDefaultKey(nil); err != nil {
			return err
		}
	}
	identity, _ := deviceid.Current()
	key, err := defaultKey()
	defer clear(key)
	state := "0"
	if err == nil {
		state = "1"
	} else if !os.IsNotExist(err) {
		state = "!"
	}
	_, err = io.WriteString(output, state+identity.UID+"\n")
	return err
}

func pairingSecret(input io.Reader) ([]byte, error) {
	var config [pairingBytes]byte
	if _, err := io.ReadFull(input, config[:]); err != nil {
		return nil, err
	}
	if config[pairingBytes-1] != 0 {
		clear(config[:])
		return nil, errors.New("分享密碼格式無效")
	}
	secret, err := security.DecodeSecret(string(config[:pairingBytes-1]))
	clear(config[:])
	return secret, err
}

func shareByUID(ctx context.Context, desktop desktopHost, endpoint, uid string, secret []byte) error {
	if !deviceRoom.MatchString(uid) {
		return errors.New("裝置 ID 無效")
	}
	client, err := signaling.Dial(ctx, endpoint, uid, signaling.RoleHost, secret)
	if err != nil {
		return err
	}
	defer client.Close()
	// 登入訊號服務後才將 ID 傳回桌面。四個固定長度封包包含結尾 NUL。
	var packets [4 * sharePacketBytes]byte
	for i := 0; i < 4; i++ {
		offset := i * sharePacketBytes
		packets[offset] = 'U'
		copy(packets[offset+1:offset+sharePacketBytes], uid[i*7:])
	}
	if _, err = desktop.output.Write(packets[:]); err != nil {
		return err
	}
	return serveHost(ctx, desktop, client, true)
}

func runUIDHost(ctx context.Context, input io.Reader, output io.Writer) error {
	secret, err := pairingSecret(input)
	if err != nil {
		return err
	}
	defer clear(secret)
	return idHost(ctx, input, output, secret)
}

func idHost(ctx context.Context, input io.Reader, output io.Writer, secret []byte) error {
	endpoint, err := signalURL(signalFile)
	if err != nil {
		return err
	}
	identity, err := deviceid.Current()
	if err != nil {
		return err
	}
	return shareByUID(ctx, desktopHost{input: input, output: output}, endpoint, identity.UID, secret)
}

func runHost(ctx context.Context, input io.Reader, output io.Writer) error {
	secret, err := pairingSecret(input)
	if err != nil {
		return err
	}
	defer clear(secret)
	return directHost(ctx, input, output, secret)
}

func directHost(ctx context.Context, input io.Reader, output io.Writer, secret []byte) error {
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	return signaling.ListenDirect(ctx, "0.0.0.0:"+signaling.DirectPort, secret, func(view context.Context, client *signaling.Client) {
		if serveHost(view, desktopHost{input: input, output: output}, client, false) != nil {
			cancel()
		}
	})
}

// 沿用 YourDesk 有序控制通道的文字協定，上限取兩端較小的桌面容量。
const clipboardLimit = 16384

func validClipboard(b []byte) bool {
	return len(b) > 0 && len(b) <= clipboardLimit && utf8.Valid(b) && bytes.IndexByte(b, 0) < 0
}
func readClipboard(r io.Reader, n uint32) ([]byte, error) {
	if n == 0 || n > clipboardLimit {
		return nil, errors.New("剪貼簿長度無效")
	}
	b := make([]byte, n)
	_, err := io.ReadFull(r, b)
	return b, err
}
