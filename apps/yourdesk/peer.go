// Linux 上的 YourDesk 應用程式橋接。WebRTC、驗證及配對由 YourDesk SDK 處理。
package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/x509"
	"encoding/binary"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/jpeg"
	"io"
	"net"
	"os"
	"os/signal"
	"regexp"
	"strings"
	"sync/atomic"
	"syscall"
	"time"

	"yourdesk/internal/deviceid"
	"yourdesk/internal/p2p"
	"yourdesk/internal/rawkey"
	"yourdesk/internal/security"
	"yourdesk/internal/signaling"
)

const (
	addressBytes  = 256
	passwordBytes = 64
	maxWidth      = 4096
	maxHeight     = 2160
	maxJPEG       = 4 * 1024 * 1024
)

// 與原生桌面交換小端序的本機影格和輸入事件。
type packet struct{ Kind, X, Y, W, H uint32 }

const (
	sizeFrame = iota + 1
	pixelFrame
	_
	endFrame
	authError
	noDesktop
	pointerEvent = 1
	keyEvent     = 2
	refreshEvent = 3
	displayEvent = 4
	clipEvent    = 9
)

var errVideo = errors.New("影片解碼失敗，重新協商格式")

type screen struct {
	decoder, h264, hevc     videoWorker
	video                   byte
	width, height           uint32
	sequence                uint64
	ready                   bool
	buttons                 uint32
	raw                     bool
	canRefresh, desktopClip bool
	display, count          int
	acknowledge             bool
}

func (s *screen) draw(output *bufio.Writer, frame p2p.Frame) error {
	if frame.Codec > 2 || frame.ViewID != 0 || len(frame.JPEG) == 0 || len(frame.JPEG) > maxJPEG ||
		frame.Width == 0 || frame.Height == 0 || frame.Width > maxWidth || frame.Height > maxHeight {
		return errors.New("不支援的 YourDesk 影格")
	}
	if !frame.Keyframe && (!s.ready || s.width != frame.Width || s.height != frame.Height || frame.Sequence != s.sequence+1) {
		s.ready = false
		return nil
	}
	var pixels []byte
	var backend uint32
	var decoded image.Image
	width, height := frame.Width, frame.Height
	if frame.Codec != 0 {
		worker := &s.h264
		if frame.Codec == 2 {
			worker = &s.hevc
			worker.hevc = true
		}
		if frame.X != 0 || frame.Y != 0 || (!frame.Keyframe && s.video != frame.Codec) {
			return errVideo
		}
		if worker.device != nil {
			if frame.JPEG[0] != frame.Codec+1 {
				return errVideo
			}
			pixels, backend = worker.appleDecode(frame.JPEG[1:], width, height, frame.Keyframe)
		} else {
			raw, idr := videoAnnexB(frame.JPEG, frame.Codec == 2)
			if raw == nil || idr != frame.Keyframe {
				return errVideo
			}
			pixels, backend = worker.decode(raw, width, height, true)
		}
		if pixels == nil {
			return errVideo
		}
	} else {
		config, err := jpeg.DecodeConfig(bytes.NewReader(frame.JPEG))
		if err != nil || frame.X >= frame.Width || frame.Y >= frame.Height || config.Width < 1 || config.Height < 1 ||
			uint32(config.Width) > frame.Width-frame.X || uint32(config.Height) > frame.Height-frame.Y {
			return errors.New("YourDesk 影格超出畫面範圍")
		}
		width, height = uint32(config.Width), uint32(config.Height)
		if frame.Keyframe && (frame.X != 0 || frame.Y != 0 || width != frame.Width || height != frame.Height) {
			return errors.New("YourDesk 關鍵影格不完整")
		}
		pixels, backend = s.decoder.decode(frame.JPEG, width, height, false)

		if pixels == nil {
			decoded, err = jpeg.Decode(bytes.NewReader(frame.JPEG))
			if err != nil {
				return err
			}
		}

	}
	s.video = frame.Codec
	if s.width != frame.Width || s.height != frame.Height {
		if err := binary.Write(output, binary.LittleEndian, packet{Kind: sizeFrame, W: frame.Width, H: frame.Height}); err != nil {
			return err
		}
	}
	if err := binary.Write(output, binary.LittleEndian, packet{Kind: pixelFrame, X: frame.X, Y: frame.Y, W: width, H: height}); err != nil {
		return err
	}
	if pixels != nil {
		if _, err := output.Write(pixels); err != nil {
			return err
		}
	} else if err := writePixels(output, decoded); err != nil {
		return err
	}
	// 沿用結束封包，舊版桌面會略過附帶的統計與能力欄位。
	end := packet{Kind: endFrame, X: uint32(len(frame.JPEG))}
	if s.desktopClip {
		end.Y |= 64
	} // 本機桌面可傳送含文字的剪貼簿事件。
	if s.canRefresh {
		end.Y |= 1
	}
	end.Y |= backend << 2
	if s.video != 0 {
		end.Y |= uint32(s.video) << 4
	}
	if s.count > 0 {
		end.W, end.H = uint32(s.display+1), uint32(s.count)
	}
	if s.acknowledge {
		end.Y |= 2
		s.acknowledge = false
	}
	if err := binary.Write(output, binary.LittleEndian, end); err != nil {
		return err
	}
	s.width, s.height, s.sequence, s.ready = frame.Width, frame.Height, frame.Sequence, true
	return output.Flush()
}

func writePixels(output io.Writer, decoded image.Image) error {
	bounds := decoded.Bounds()
	row := make([]byte, bounds.Dx()*4)
	for y := bounds.Min.Y; y < bounds.Max.Y; y++ {
		for x := bounds.Min.X; x < bounds.Max.X; x++ {
			offset := (x - bounds.Min.X) * 4
			if ycbcr, ok := decoded.(*image.YCbCr); ok {
				c := ycbcr.COffset(x, y)
				r, g, b := color.YCbCrToRGB(ycbcr.Y[ycbcr.YOffset(x, y)], ycbcr.Cb[c], ycbcr.Cr[c])
				row[offset], row[offset+1], row[offset+2] = b, g, r
			} else {
				r, g, b, _ := decoded.At(x, y).RGBA()
				row[offset], row[offset+1], row[offset+2] = byte(b>>8), byte(g>>8), byte(r>>8)
			}
		}
		if _, err := output.Write(row); err != nil {
			return err
		}
	}
	return nil
}

var specialKeys = map[uint32]string{
	0xff1b: "escape", 0xff08: "backspace", 0xff09: "tab", 0xff0d: "enter", 0xff50: "home",
	0xff51: "arrowleft", 0xff52: "arrowup", 0xff53: "arrowright", 0xff54: "arrowdown", 0xff55: "pageup",
	0xff56: "pagedown", 0xff57: "end", 0xffff: "delete", 0xff63: "insert", 0xffe5: "capslock", 0xffe1: "shift", 0xffe2: "shift",
	0xffe3: "control", 0xffe4: "control", 0xffe9: "alt", 0xffea: "alt", 0xffeb: "meta", 0xffec: "meta", ' ': "space",
}

func (s *screen) input(command packet, send func(p2p.Control) error) error {
	if !s.ready {
		return nil
	}
	switch command.Kind {
	case keyEvent:
		// 桌面附帶 Linux 實體鍵碼。原生 SDK 使用 PC 掃描碼及 E0 旗標。
		if s.raw && command.W != 0 && command.Y <= 1 {
			if code := pcScans[command.W&255]; code != 0 {
				return send(p2p.Control{Type: "raw-key", RawKey: &rawkey.Event{Platform: "windows", Code: code, Modifiers: uint64(command.W>>8) & 15, Down: command.Y == 1, Repeat: command.W&(1<<16) != 0}})
			}
		}
		key := specialKeys[command.X]
		if command.X >= 0xffbe && command.X <= 0xffc9 {
			key = []string{"f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12"}[command.X-0xffbe]
		} else if command.X >= '!' && command.X <= '~' {
			key = strings.ToLower(string(rune(command.X)))
		}
		if key != "" && command.Y <= 1 {
			return send(p2p.Control{Type: "key", Key: key, Down: command.Y == 1})
		}
	case pointerEvent:
		if command.X >= s.width || command.Y >= s.height || command.W > 31 {
			return nil
		}
		x := float64(command.X) / float64(max(1, s.width-1))
		y := float64(command.Y) / float64(max(1, s.height-1))
		for _, button := range []struct {
			bit    uint32
			number int
		}{{1, 1}, {2, 3}, {4, 2}} {
			if (s.buttons^command.W)&button.bit != 0 {
				if err := send(p2p.Control{Type: "button", Button: button.number, X: x, Y: y, Down: command.W&button.bit != 0}); err != nil {
					return err
				}
			}
		}
		previous := s.buttons
		s.buttons = command.W
		if pressed := command.W &^ previous; pressed&24 != 0 {
			delta := 1.0
			if pressed&16 != 0 {
				delta = -1
			}
			if err := send(p2p.Control{Type: "move", X: x, Y: y}); err != nil {
				return err
			}
			return send(p2p.Control{Type: "wheel", Delta: delta})
		}
		return send(p2p.Control{Type: "move", X: x, Y: y})
	}
	return nil
}

var deviceRoom = regexp.MustCompile(`^YD-[A-Z2-7]{4}(-[A-Z2-7]{4}){4}$`)

// 與 YourDesk 的 cmd/desktop 入口一致。僅在使用者選擇 ID 配對時使用。
const defaultSignalURL = "wss://desktop.mars-cloud.com:8080/ws"
const signalFile = "/opt/agenticos/yourdesk/signal.conf"

func signalURL(path string) (string, error) {
	f, err := os.Open(path)
	if errors.Is(err, os.ErrNotExist) {
		return defaultSignalURL, nil
	}
	if err != nil {
		return "", err
	}
	defer f.Close()
	b, err := io.ReadAll(io.LimitReader(f, 2049))
	if err != nil || len(b) > 2048 {
		return "", errors.New("無法讀取配對服務設定")
	}
	endpoint := strings.TrimSpace(string(b))
	if strings.ContainsAny(endpoint, " \r\n\t#") || !(strings.HasPrefix(endpoint, "wss://") || strings.HasPrefix(endpoint, "https://")) {
		return "", errors.New("需要 WSS 或 HTTPS 配對服務")
	}
	return security.SecureSignalURL(endpoint)
}

func dialViewer(ctx context.Context, target, path string, secret []byte) (*signaling.Client, error) {
	room := strings.ToUpper(strings.TrimSpace(target))
	if deviceRoom.MatchString(room) {
		endpoint, err := signalURL(path)
		if err != nil {
			return nil, err
		}
		return signaling.Dial(ctx, endpoint, room, signaling.RoleViewer, secret)
	}
	address, ok := signaling.DirectAddress(target)
	if !ok {
		return nil, errors.New("請輸入 YourDesk 裝置 ID 或 IP 位址")
	}
	return signaling.DialDirect(ctx, address, secret)
}

func viewer(ctx context.Context, input io.Reader, out io.Writer) error {
	var config [addressBytes + passwordBytes]byte
	if _, err := io.ReadFull(input, config[:]); err != nil {
		return err
	}
	defer clear(config[:])
	value := func(bytes []byte) string {
		if n := strings.IndexByte(string(bytes), 0); n >= 0 {
			bytes = bytes[:n]
		}
		return string(bytes)
	}
	target := value(config[:addressBytes])
	secret, err := security.DecodeSecret(value(config[addressBytes:]))
	clear(config[addressBytes:])
	output := bufio.NewWriterSize(out, 65536)
	status := func(kind uint32) error {
		if err := binary.Write(output, binary.LittleEndian, packet{Kind: kind}); err != nil {
			return err
		}
		return output.Flush()
	}
	if err != nil {
		return status(authError)
	}
	defer clear(secret)
	setup, stopSetup := context.WithTimeout(ctx, 25*time.Second)
	defer stopSetup()
	signalingClient, err := dialViewer(setup, target, signalFile, secret)
	if err != nil {
		return err
	}
	defer signalingClient.Close()
	frames := make(chan p2p.Frame, 2)
	desktopUnavailable := make(chan struct{}, 1)
	reports := make(chan p2p.Control, 8)
	var overflow, raw, clipRemote, desktopClip atomic.Bool
	clips := make(chan []byte, 8)
	peer, err := p2p.NewViewer(setup, signalingClient, func(frame p2p.Frame) {
		select {
		case frames <- frame:
		default:
			overflow.Store(true)
		}
	}, func(event p2p.Control) {
		switch event.Type {
		case "keyboard-capabilities":
			raw.Store(true)
		case "clipboard-capabilities":
			clipRemote.Store(true)
		case "clipboard-text":
			if clipRemote.Load() && validClipboard(event.Clipboard) {
				select {
				case clips <- event.Clipboard:
				default:
				}
			}
		}
		if event.Type == "displays" && event.Display != nil && event.DisplayCount >= 0 && event.DisplayCount <= 65535 &&
			*event.Display >= 0 && *event.Display < max(1, event.DisplayCount) {
			select {
			case reports <- event:
			default: // 主機每秒重送目前的螢幕狀態。
			}
		}
		if event.Type == "desktop-unavailable" {
			select {
			case desktopUnavailable <- struct{}{}:
			default:
			}
		}
	})
	if err != nil {
		return err
	}
	defer peer.Close()
	stopSetup()
	type localEvent struct {
		packet
		text []byte
	}
	commands := make(chan localEvent, 8)
	listen, stop := context.WithCancel(ctx)
	defer stop()
	go func() {
		defer close(commands)
		for {
			var command localEvent
			if binary.Read(input, binary.LittleEndian, &command.packet) != nil {
				return
			}
			if command.Kind == clipEvent {
				if command.X == 0 {
					desktopClip.Store(true)
					continue
				}
				var err error
				command.text, err = readClipboard(input, command.X)
				if err != nil {
					return
				}
			}
			select {
			case commands <- command:
			case <-listen.Done():
				return
			}
		}
	}()
	recovery := time.NewTicker(time.Second)
	defer recovery.Stop()
	firstFrame := time.NewTimer(20 * time.Second)
	defer firstFrame.Stop()
	var current screen
	defer current.decoder.close()
	defer current.h264.close()
	defer current.hevc.close()
	hevcAllowed := current.hevc.supportsVideo(ctx, true)
	videoAllowed := current.h264.supportsVideo(ctx, false)
	advertise := func() {
		if desktopClip.Load() {
			_ = peer.SendControl(p2p.Control{Type: "clipboard-capabilities"})
		}
		caps := p2p.Control{Type: "video-capabilities", KeyframeInterval: 10}
		if hevcAllowed {
			caps.Codecs = append(caps.Codecs, 2)
		}
		if videoAllowed {
			caps.Codecs = append(caps.Codecs, 1)
		}
		_ = peer.SendControl(caps)
	}
	advertised := false
	var request uint64
	var switching time.Time
	var known, awaitingReport bool
	var refreshBusy atomic.Bool
	var nextRefresh time.Time
	requestFrame := func() {
		if !peer.SupportsCommand("video.keyframe") || time.Now().Before(nextRefresh) || !refreshBusy.CompareAndSwap(false, true) {
			return
		}
		nextRefresh = time.Now().Add(500 * time.Millisecond)
		go func() {
			defer refreshBusy.Store(false)
			call, cancel := context.WithTimeout(listen, time.Second)
			defer cancel()
			_, _ = peer.CallCommand(call, "video.keyframe")
		}()
	}
	for {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-peer.Done():
			return nil
		case <-desktopUnavailable:
			return status(noDesktop)
		case <-firstFrame.C:
			if !current.ready {
				return errors.New("YourDesk 沒有送出畫面")
			}
		case data := <-clips:
			if desktopClip.Load() && current.ready {
				if err := binary.Write(output, binary.LittleEndian, packet{Kind: clipEvent, X: uint32(len(data))}); err != nil {
					return err
				}
				if _, err := output.Write(data); err != nil {
					return err
				}
				if err := output.Flush(); err != nil {
					return err
				}
			}
		case report := <-reports:
			if report.DisplayRequest < request {
				continue
			}
			request = report.DisplayRequest
			if !known || awaitingReport || current.display != *report.Display || current.count != report.DisplayCount {
				current.ready = false
				current.buttons = 0
				current.display, current.count = *report.Display, report.DisplayCount
				known, awaitingReport = true, false
				requestFrame()
			}
		case frame := <-frames:
			// 控制與影像通道可能亂序，等主機確認後只接受該螢幕的完整起始畫面。
			if awaitingReport || (known && (current.count == 0 || frame.Display != current.display)) {
				continue
			}
			current.acknowledge = !switching.IsZero()
			if overflow.Swap(false) {
				current.ready = false
			}
			current.desktopClip = desktopClip.Load()
			current.canRefresh = peer.SupportsCommand("video.keyframe")
			if !advertised {
				advertise()
				advertised = true
			}
			if frame.Codec == 2 && !hevcAllowed || frame.Codec == 1 && !videoAllowed {
				requestFrame()
				continue
			}
			if err := current.draw(output, frame); err != nil {
				if errors.Is(err, errVideo) {
					current.ready = false
					if frame.Codec == 2 {
						current.hevc.close()
						hevcAllowed = false
					} else {
						current.h264.close()
						videoAllowed = false
					}
					advertise()
					requestFrame()
					continue
				}
				return err
			}
			if current.ready {
				firstFrame.Stop()
				switching = time.Time{}
			} else {
				// 缺少參考幀時立刻請求補幀，既有節流器會合併連續缺口。
				requestFrame()
			}
		case command, ok := <-commands:
			if !ok {
				return nil
			}
			if command.Kind == clipEvent {
				if current.ready && clipRemote.Load() && validClipboard(command.text) {
					if err := peer.SendControl(p2p.Control{Type: "clipboard-text", Clipboard: command.text}); err != nil {
						return err
					}
				}
				continue
			}
			if command.Kind == refreshEvent {
				requestFrame()
				continue
			}
			if command.Kind == displayEvent {
				if !switching.IsZero() {
					continue
				}
				switching = time.Now()
				current.ready = false
				current.buttons = 0
				if command.X < 1 || command.X > uint32(current.count) || command.H != uint32(current.display+1) {
					requestFrame()
					continue
				}
				target := int(command.X) - 1
				request++
				awaitingReport = true
				if err := peer.SendControl(p2p.Control{Type: "display-select", Display: &target, DisplayRequest: request}); err != nil {
					return err
				}
				continue
			}
			// 舊版桌面不附螢幕編號，只有單一螢幕時能確定輸入目標。
			legacySingle := current.count == 1 && command.H == 0
			if known && !legacySingle && command.H != uint32(current.display+1) {
				continue
			}
			current.raw = raw.Load()
			if err := current.input(command.packet, func(event p2p.Control) error {
				if known {
					display := current.display
					event.Display = &display
				}
				return peer.SendControl(event)
			}); err != nil {
				return err
			}
		case <-recovery.C:
			if peer.Connected() {
				advertise()
			}
			if !switching.IsZero() && time.Since(switching) > 10*time.Second {
				return errors.New("YourDesk 切換螢幕逾時")
			}
			if !current.ready && !awaitingReport {
				requestFrame()
			}
		}
	}
}

func main() {
	if os.Geteuid() == 0 {
		os.Exit(2)
	}
	if len(os.Args) == 2 {
		switch os.Args[1] {
		case "--device-info", "--save-password", "--clear-password":
			if deviceInfo(os.Args[1], os.Stdin, os.Stdout) != nil {
				os.Exit(1)
			}
			return
		}
	}
	if len(os.Args) == 2 && os.Args[1] == "--device-id" {
		identity, err := deviceid.Current()
		if err != nil {
			os.Exit(1)
		}
		if _, err = os.Stdout.WriteString(identity.UID + "\n"); err != nil {
			os.Exit(1)
		}
		return
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	run := viewer
	if len(os.Args) == 2 && (os.Args[1] == "--host-default" || os.Args[1] == "--host-uid-default") {
		key, err := defaultKey()
		if err != nil {
			os.Exit(1)
		}
		defer clear(key)
		if os.Args[1] == "--host-default" {
			run = func(ctx context.Context, in io.Reader, out io.Writer) error { return directHost(ctx, in, out, key) }
		} else {
			run = func(ctx context.Context, in io.Reader, out io.Writer) error { return idHost(ctx, in, out, key) }
		}
	} else if len(os.Args) == 2 && os.Args[1] == "--host" {
		run = runHost
	} else if len(os.Args) == 2 && os.Args[1] == "--host-uid" {
		run = runUIDHost
	} else if len(os.Args) != 1 {
		os.Exit(2)
	}
	if err := run(ctx, os.Stdin, os.Stdout); err != nil {
		// 只記錄錯誤類別，不輸出配對資料、網址或網路回覆。
		var dns *net.DNSError
		var cert x509.UnknownAuthorityError
		var validity x509.CertificateInvalidError
		var op *net.OpError
		var code syscall.Errno
		switch {
		case errors.As(err, &dns):
			fmt.Fprintln(os.Stderr, "YourDesk DNS")
		case errors.As(err, &cert):
			fmt.Fprintln(os.Stderr, "YourDesk TLS CA")
		case errors.As(err, &validity):
			fmt.Fprintln(os.Stderr, "YourDesk TLS validity", validity.Reason)
		case errors.As(err, &code):
			fmt.Fprintln(os.Stderr, "YourDesk errno", int(code))
		case errors.As(err, &op):
			fmt.Fprintln(os.Stderr, "YourDesk net", op.Op)
		case errors.Is(err, context.DeadlineExceeded):
			fmt.Fprintln(os.Stderr, "YourDesk timeout")
		default:
			fmt.Fprintf(os.Stderr, "YourDesk %T\n", err)
		}
		os.Exit(1)
	}
}
