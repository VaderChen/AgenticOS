// Linux 上的 YourDesk 應用程式橋接。WebRTC、驗證及配對由 YourDesk SDK 處理。
package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/binary"
	"errors"
	"image"
	"image/color"
	"image/jpeg"
	"io"
	"os"
	"os/signal"
	"strings"
	"sync/atomic"
	"syscall"
	"time"

	"yourdesk/internal/p2p"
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
)

type screen struct {
	width, height uint32
	sequence      uint64
	ready         bool
	buttons       uint32
}

func (s *screen) draw(output *bufio.Writer, frame p2p.Frame) error {
	if frame.Codec != 0 || frame.ViewID != 0 || len(frame.JPEG) == 0 || len(frame.JPEG) > maxJPEG ||
		frame.Width == 0 || frame.Height == 0 || frame.Width > maxWidth || frame.Height > maxHeight {
		return errors.New("不支援的 YourDesk 影格")
	}
	if !frame.Keyframe && (!s.ready || s.width != frame.Width || s.height != frame.Height || frame.Sequence != s.sequence+1) {
		s.ready = false
		return nil
	}
	config, err := jpeg.DecodeConfig(bytes.NewReader(frame.JPEG))
	if err != nil || frame.X >= frame.Width || frame.Y >= frame.Height || config.Width < 1 || config.Height < 1 ||
		uint32(config.Width) > frame.Width-frame.X || uint32(config.Height) > frame.Height-frame.Y {
		return errors.New("YourDesk 影格超出畫面範圍")
	}
	width, height := uint32(config.Width), uint32(config.Height)
	if frame.Keyframe && (frame.X != 0 || frame.Y != 0 || width != frame.Width || height != frame.Height) {
		return errors.New("YourDesk 關鍵影格不完整")
	}
	decoded, err := jpeg.Decode(bytes.NewReader(frame.JPEG))
	if err != nil {
		return err
	}
	if s.width != frame.Width || s.height != frame.Height {
		if err := binary.Write(output, binary.LittleEndian, packet{Kind: sizeFrame, W: frame.Width, H: frame.Height}); err != nil {
			return err
		}
	}
	if err := binary.Write(output, binary.LittleEndian, packet{Kind: pixelFrame, X: frame.X, Y: frame.Y, W: width, H: height}); err != nil {
		return err
	}
	if err := writePixels(output, decoded); err != nil {
		return err
	}
	if err := binary.Write(output, binary.LittleEndian, packet{Kind: endFrame}); err != nil {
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
	0xff56: "pagedown", 0xff57: "end", 0xffff: "delete", 0xffe1: "shift", 0xffe2: "shift",
	0xffe3: "control", 0xffe4: "control", 0xffe9: "alt", 0xffea: "alt", 0xffeb: "meta", 0xffec: "meta", ' ': "space",
}

func (s *screen) input(command packet, send func(p2p.Control) error) error {
	if !s.ready {
		return nil
	}
	switch command.Kind {
	case keyEvent:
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
		x := float64(command.X) / float64(s.width)
		y := float64(command.Y) / float64(s.height)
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
			return send(p2p.Control{Type: "wheel", Delta: delta})
		}
		return send(p2p.Control{Type: "move", X: x, Y: y})
	}
	return nil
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
	address, ok := signaling.DirectAddress(value(config[:addressBytes]))
	if !ok {
		return errors.New("YourDesk 直連需要 IP 位址")
	}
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
	signalingClient, err := signaling.DialDirect(setup, address, secret)
	if err != nil {
		return err
	}
	defer signalingClient.Close()
	frames := make(chan p2p.Frame, 2)
	desktopUnavailable := make(chan struct{}, 1)
	var overflow atomic.Bool
	peer, err := p2p.NewViewer(setup, signalingClient, func(frame p2p.Frame) {
		select {
		case frames <- frame:
		default:
			overflow.Store(true)
		}
	}, func(event p2p.Control) {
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
	commands := make(chan packet, 8)
	listen, stop := context.WithCancel(ctx)
	defer stop()
	go func() {
		defer close(commands)
		for {
			var command packet
			if binary.Read(input, binary.LittleEndian, &command) != nil {
				return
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
		case frame := <-frames:
			if overflow.Swap(false) {
				current.ready = false
			}
			if err := current.draw(output, frame); err != nil {
				return err
			}
			if current.ready {
				firstFrame.Stop()
			}
		case command, ok := <-commands:
			if !ok {
				return nil
			}
			if err := current.input(command, peer.SendControl); err != nil {
				return err
			}
		case <-recovery.C:
			if !current.ready && peer.SupportsCommand("video.keyframe") {
				recoveryContext, cancel := context.WithTimeout(ctx, 200*time.Millisecond)
				_, _ = peer.CallCommand(recoveryContext, "video.keyframe")
				cancel()
			}
		}
	}
}

func main() {
	if os.Geteuid() == 0 {
		os.Exit(2)
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	run := viewer
	if len(os.Args) == 2 && os.Args[1] == "--host" {
		run = runHost
	} else if len(os.Args) != 1 {
		os.Exit(2)
	}
	if run(ctx, os.Stdin, os.Stdout) != nil {
		os.Exit(1)
	}
}
