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
	packets := make(chan [8]byte, 32)
	go func() {
		defer close(packets)
		frame := make([]byte, 8+64*64*3)
		frame[0], frame[2], frame[4] = 'F', 64, 64
		for {
			var msg [8]byte
			if _, err := io.ReadFull(out, msg[:]); err != nil {
				return
			}
			switch msg[0] {
			case 'F':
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
	for _, key := range []struct {
		code int
		mods uint64
		down byte
		scan byte
	}{{55, 8, 1, 29}, {8, 8, 1, 46}, {8, 8, 0, 46}, {55, 0, 0, 29}, {56, 1, 1, 42}} {
		send(p2p.Control{Type: "raw-key", RawKey: &rawkey.Event{Platform: "darwin", Code: key.code, Modifiers: key.mods, Down: key.down == 1}}, [8]byte{'K', key.down, key.scan})
	}
	send(p2p.Control{Type: "button", Button: 1, X: 1, Y: 1, Down: true}, [8]byte{'P', 1, 63, 0, 63})
	send(p2p.Control{Type: "raw-key-reset"}, [8]byte{'R'})
	send(p2p.Control{Type: "move", X: 0, Y: 0}, [8]byte{'P'})
}
