package main

import (
	"bytes"
	"context"
	"io"
	"os"
	"os/exec"
	"testing"
	"time"
	"yourdesk/internal/p2p"
	"yourdesk/internal/rawkey"
	"yourdesk/internal/security"
	"yourdesk/internal/signaling"
)

func TestInputNative(t *testing.T) {
	var input hostInput
	var out bytes.Buffer
	desktop := desktopHost{output: &out}
	stream := hostStream{width: 640, height: 360}
	for _, e := range []rawkey.Event{
		{Platform: "darwin", Code: 8, Modifiers: 8, Down: true},
		{Platform: "darwin", Code: 8, Modifiers: 8},
		{Platform: "darwin", Code: 123, Down: true},
		{Platform: "darwin", Code: 123},
		{Platform: "windows", Code: 285, Down: true},
		{Platform: "windows", Code: 285},
		{Platform: "darwin", DisableMapping: true, Code: 55, Down: true},
		{Platform: "windows", Code: 512, Down: true},
		{Platform: "unknown", Code: 42, Down: true},
	} {
		if err := input.forward(desktop, &stream, p2p.Control{Type: "raw-key", RawKey: &e}); err != nil {
			t.Fatal(err)
		}
	}
	if err := input.forward(desktop, &stream, p2p.Control{Type: "raw-key-reset"}); err != nil {
		t.Fatal(err)
	}
	for _, scan := range []int{29, 46, -46, -29, 105, -105, 97, -97, 125, 0} {
		want := []byte{'K', 1, byte(scan), 0, 0, 0, 0, 0}
		if scan < 0 {
			want[1] = 0
			want[2] = byte(-scan)
		}
		if scan == 0 {
			want[0] = 'R'
			want[1] = 0
		}
		if got := out.Next(8); !bytes.Equal(got, want) {
			t.Fatalf("事件 %v 預期 %v", got, want)
		}
	}
	if out.Len() != 0 || input != (hostInput{}) {
		t.Fatal("重設後仍有輸入狀態")
	}
}

// 僅在隔離網路內使用合成桌面，不操作使用者的工作階段。
func TestInputWebRTC(t *testing.T) {
	if os.Getenv("AOS_YD_ISOLATED") != "1" {
		t.Skip("需隔離測試環境")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, "/peer", "--host")
	in, err := cmd.StdinPipe()
	if err != nil {
		t.Fatal(err)
	}
	out, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	if err = cmd.Start(); err != nil {
		t.Fatal(err)
	}
	defer func() { cancel(); cmd.Wait() }()
	const fixture = "0123456789abcdef01234567"
	secret, err := security.DecodeSecret(fixture)
	if err != nil {
		t.Fatal(err)
	}
	if _, err = io.WriteString(in, fixture+"\x00"); err != nil {
		t.Fatal(err)
	}
	received := make(chan string, 1)
	returned := make(chan string, 1)
	packets := make(chan [8]byte, 32)
	go func() {
		defer close(packets)
		sent := false
		frame := make([]byte, 8+64*64*3)
		frame[0], frame[2], frame[4] = 'F', 64, 64
		for {
			var msg [8]byte
			if _, err := io.ReadFull(out, msg[:]); err != nil {
				return
			}
			switch msg[0] {
			case 'C':
				data, err := readClipboard(out, uint32(frameWord(msg[:], 2)))
				if err != nil {
					return
				}
				received <- string(data)
			case 'F':
				if msg[6] == 2 {
					frame[7] = 128
				} else {
					frame[7] = 0
				}
				if msg[6] == 1 && !sent {
					data := []byte("回傳🍎")
					sent = true
					frame[6] = byte(len(data))
					if _, err := in.Write(frame[:8]); err != nil {
						return
					}
					if _, err := in.Write(data); err != nil {
						return
					}
					if _, err := in.Write(frame[8:]); err != nil {
						return
					}
					frame[6] = 0
					frame[7] = 0
					continue
				}
				if _, err := in.Write(frame); err != nil {
					return
				}
			case 'R', 'K', 'P':
				select {
				case packets <- msg:
				case <-ctx.Done():
					return
				}
			}
		}
	}()
	var sock *signaling.Client
	for i := 0; i < 50; i++ {
		sock, err = signaling.DialDirect(ctx, "127.0.0.1:47823", secret)
		if err == nil {
			break
		}
		time.Sleep(80 * time.Millisecond)
	}
	if err != nil {
		t.Fatal(err)
	}
	defer sock.Close()
	caps, frames := make(chan struct{}, 1), make(chan struct{}, 1)
	peer, err := p2p.NewViewer(ctx, sock, func(f p2p.Frame) {
		select {
		case frames <- struct{}{}:
		default:
		}
	}, func(c p2p.Control) {
		if c.Type == "clipboard-text" {
			returned <- string(c.Clipboard)
		}
		if c.Type == "keyboard-capabilities" && c.Platform == "linux" {
			select {
			case caps <- struct{}{}:
			default:
			}
		}
	})
	if err != nil {
		t.Fatal(err)
	}
	defer peer.Close()
	for _, ready := range []chan struct{}{frames, caps} {
		select {
		case <-ready:
		case <-ctx.Done():
			t.Fatal("未收到畫面或鍵盤能力")
		}
	}
	send := func(c p2p.Control, want [8]byte) {
		t.Helper()
		if err := peer.SendControl(c); err != nil {
			t.Fatal(err)
		}
		select {
		case got := <-packets:
			if got != want {
				t.Fatalf("%v 收到 %v，預期 %v", c.Type, got, want)
			}
		case <-ctx.Done():
			t.Fatal("未收到桌面事件", c.Type)
		}
	}
	if err := peer.SendControl(p2p.Control{Type: "clipboard-capabilities"}); err != nil {
		t.Fatal(err)
	}
	if err := peer.SendControl(p2p.Control{Type: "clipboard-text", Clipboard: []byte("剪貼簿🖥")}); err != nil {
		t.Fatal(err)
	}
	for ch, want := range map[chan string]string{received: "剪貼簿🖥", returned: "回傳🍎"} {
		select {
		case got := <-ch:
			if got != want {
				t.Fatal(got)
			}
		case <-ctx.Done():
			t.Fatal("未收到剪貼簿", want)
		}
	}
	// 逐筆核對原生控制通道送至桌面的順序，包括左右修飾鍵與放開順序。
	type stroke struct {
		code     int
		scan     byte
		modifier uint64
	}
	chord := func(platform string, keys ...stroke) {
		t.Helper()
		var mods uint64
		emit := func(k stroke, down byte) {
			send(p2p.Control{Type: "raw-key", RawKey: &rawkey.Event{Platform: platform, Code: k.code, Modifiers: mods, Down: down == 1}}, [8]byte{'K', down, k.scan})
		}
		for _, k := range keys {
			mods |= k.modifier
			emit(k, 1)
		}
		for i := len(keys) - 1; i >= 0; i-- {
			mods &^= keys[i].modifier
			emit(keys[i], 0)
		}
	}
	commandKey, shift := stroke{55, 29, 8}, stroke{56, 42, 1}
	chord("darwin", stroke{90, 190, 0})
	chord("darwin", commandKey, stroke{8, 46, 0}) // 複製
	chord("darwin", commandKey, stroke{9, 47, 0}) // 貼上
	chord("darwin", commandKey, shift, stroke{9, 47, 0})
	chord("darwin", commandKey, shift, stroke{6, 44, 0})    // 重做
	chord("darwin", stroke{58, 56, 4}, stroke{123, 105, 0}) // Option + 左
	ctrl, alt := stroke{29, 29, 2}, stroke{56, 56, 4}
	chord("windows", ctrl, alt, stroke{47, 47, 0})
	chord("windows", ctrl, stroke{42, 42, 1}, stroke{1, 1, 0})
	chord("windows", alt, stroke{15, 15, 0})
	chord("windows", stroke{285, 97, 2}, stroke{312, 100, 4}, stroke{339, 111, 0})
	chord("windows", stroke{347, 125, 8}, stroke{331, 105, 0})
	send(p2p.Control{Type: "raw-key", RawKey: &rawkey.Event{Platform: "darwin", Code: 56, Modifiers: 1, Down: true}}, [8]byte{'K', 1, 42})
	send(p2p.Control{Type: "button", Button: 1, X: 1, Y: 1, Down: true}, [8]byte{'P', 1, 63, 0, 63})
	send(p2p.Control{Type: "raw-key-reset"}, [8]byte{'R'})
	chord("windows", stroke{30, 30, 0}) // 重設後不應帶入 Shift
	send(p2p.Control{Type: "move", X: 0, Y: 0}, [8]byte{'P'})
}

func TestInputSDKCoverage(t *testing.T) {
	for code := 1; code <= 511; code++ {
		name := rawkey.Name("windows", code)
		if name == "" {
			continue
		}
		scan := rawScan(rawkey.Event{Platform: "windows", Code: code})
		if scan == 0 || scan >= uint16(len(hostInput{}.held)) || pcScans[scan] != code {
			t.Errorf("原生鍵碼 %d %s 無法往返，桌面鍵碼 %d", code, name, scan)
		}
	}
}

func TestInputViewer(t *testing.T) {
	s := screen{ready: true, raw: true}
	for _, scan := range []uint32{29, 47, 54, 69, 71, 83, 96, 97, 98, 100, 103, 111, 119, 125, 126, 183, 194} {
		var event p2p.Control
		if err := s.input(packet{Kind: keyEvent, W: scan | 2<<8, Y: 1}, func(c p2p.Control) error { event = c; return nil }); err != nil {
			t.Fatal(err)
		}
		if event.RawKey == nil || rawScan(*event.RawKey) != uint16(scan) || event.RawKey.Modifiers != 2 {
			t.Fatalf("實體鍵 %d %v", scan, event)
		}
	}
	for _, b := range [][]byte{nil, {0xff}, {0}, make([]byte, clipboardLimit+1)} {
		if validClipboard(b) {
			t.Fatal("不應接受無效文字")
		}
	}
}
