package main

import (
	"bytes"
	"context"
	"encoding/binary"
	"errors"
	"image"
	"image/jpeg"
	"io"
	"math"
	"strings"
	"sync/atomic"
	"time"

	"yourdesk/internal/p2p"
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
	width, height uint16
	sequence      uint64
	rgb, rgba     []byte
	encoded       bytes.Buffer
}

var keyScans = map[string]uint16{
	"escape": 1, "backspace": 14, "tab": 15, "enter": 28, "control": 29, "shift": 42,
	"alt": 56, "space": 57, "home": 102, "arrowup": 103, "pageup": 104,
	"arrowleft": 105, "arrowright": 106, "end": 107, "arrowdown": 108, "pagedown": 109,
	"insert": 110, "delete": 111, "meta": 125, "f11": 87, "f12": 88,
	"[": 26, "]": 27, "-": 12, "=": 13, ";": 39, "'": 40, "`": 41,
	"\\": 43, ",": 51, ".": 52, "/": 53,
}

func localScan(key string) uint16 {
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

type hostInput struct {
	x, y     uint16
	buttons  byte
	position bool
}

func (input *hostInput) forward(desktop desktopHost, stream *hostStream, event p2p.Control) error {
	if stream.width == 0 || stream.height == 0 {
		return nil
	}
	switch event.Type {
	case "key":
		if scan := localScan(event.Key); scan != 0 {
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
		x, y := uint16(event.X*float64(stream.width-1)), uint16(event.Y*float64(stream.height-1))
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
	if cap(stream.rgba) < count*4 {
		stream.rgba = make([]byte, count*4)
	} else {
		stream.rgba = stream.rgba[:count*4]
	}
	if _, err := io.ReadFull(desktop.input, stream.rgb); err != nil {
		return err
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

func (stream *hostStream) capture(desktop desktopHost, peer *p2p.Peer, full bool) (bool, error) {
	var request [sharePacketBytes]byte
	request[0], request[1] = 'F', 1
	if full {
		request[2] = 1
	}
	if _, err := desktop.output.Write(request[:]); err != nil {
		return false, err
	}
	var header [sharePacketBytes]byte
	if _, err := io.ReadFull(desktop.input, header[:]); err != nil {
		return false, err
	}
	width, height := frameWord(header[:], 2), frameWord(header[:], 4)
	if width == 0 || height == 0 || width > maxWidth || height > maxHeight {
		return false, errors.New("分享畫面的解析度不受支援")
	}
	stream.width, stream.height = width, height
	var rect [sharePacketBytes]byte
	switch header[0] {
	case 'N':
		return false, nil
	case 'F':
		err := stream.sendRect(desktop, peer, 0, 0, width, height, true)
		if errors.Is(err, p2p.ErrFrameDropped) {
			return true, nil
		}
		return false, err
	case 'D':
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

func serveHost(ctx context.Context, desktop desktopHost, client *signaling.Client) error {
	view, cancel := context.WithCancel(ctx)
	defer cancel()
	commands := make(chan p2p.Control, 64)
	setup, stopSetup := context.WithTimeout(view, 20*time.Second)
	defer stopSetup()
	peer, err := p2p.NewHost(setup, client, func(event p2p.Control) {
		switch event.Type {
		case "move", "button", "wheel", "key":
			select {
			case commands <- event:
			default:
				if event.Type != "move" {
					cancel()
				}
			}
		}
	})
	if err != nil {
		return nil
	}
	defer peer.Close()
	stopSetup()
	var force, reset atomic.Bool
	force.Store(true)
	_ = peer.RegisterCommand("video.keyframe", func(context.Context) (any, error) {
		force.Store(true)
		return map[string]bool{"requested": true}, nil
	})
	_ = peer.RegisterCommand("input.reset", func(context.Context) (any, error) {
		reset.Store(true)
		return map[string]bool{"requested": true}, nil
	})
	var announce bool
	defer func() {
		if announce {
			_ = desktop.write('E', 0, 0, 0)
		}
	}()
	var stream hostStream
	var input hostInput
	tick := time.NewTicker(time.Second / 15)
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
				if err := input.forward(desktop, &stream, command); err != nil {
					return err
				}
			}
		case <-tick.C:
			if !peer.Connected() {
				continue
			}
			if !announce {
				if err := desktop.write('A', 0, 0, 0); err != nil {
					return err
				}
				announce = true
				connectLimit.Stop()
			}
			if reset.Swap(false) {
				if err := desktop.write('R', 0, 0, 0); err != nil {
					return err
				}
				input = hostInput{}
			}
			need, err := stream.capture(desktop, peer, force.Swap(false))
			if err != nil {
				return err
			}
			if need {
				force.Store(true)
			}
		}
	}
}

func runHost(ctx context.Context, input io.Reader, output io.Writer) error {
	var config [pairingBytes]byte
	if _, err := io.ReadFull(input, config[:]); err != nil {
		return err
	}
	if config[pairingBytes-1] != 0 {
		clear(config[:])
		return errors.New("分享密碼格式無效")
	}
	secret, err := security.DecodeSecret(string(config[:pairingBytes-1]))
	clear(config[:])
	if err != nil {
		return err
	}
	defer clear(secret)
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	return signaling.ListenDirect(ctx, "0.0.0.0:"+signaling.DirectPort, secret, func(view context.Context, client *signaling.Client) {
		if serveHost(view, desktopHost{input: input, output: output}, client) != nil {
			cancel()
		}
	})
}
