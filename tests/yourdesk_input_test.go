package main

import (
	"bytes"
	"context"
	"encoding/base64"
	"encoding/binary"
	"image"
	"image/jpeg"
	"image/png"
	"io"
	"math/rand"
	"os"
	"os/exec"
	"testing"
	"time"
	"yourdesk/internal/clipboard"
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
	// 初始畫面後沒有損傷通知。僅在主機要求完整擷取時才回傳新的內容。
	snapshots := make(chan []byte, 8)
	received := make(chan string, 1)
	returned := make(chan string, 1)
	packets := make(chan [8]byte, 32)
	blocked, resume := make(chan struct{}), make(chan struct{})
	go func() {
		defer close(packets)
		var collected []byte
		sent := false
		initial := true
		frame := make([]byte, 8+64*64*3)
		frame[0], frame[2], frame[4] = 'F', 64, 64
		for {
			var msg [8]byte
			if _, err := io.ReadFull(out, msg[:]); err != nil {
				return
			}
			switch msg[0] {
			case 'C':
				size := binary.LittleEndian.Uint32(msg[2:])
				if size > 9<<20 {
					return
				}
				part := uint32(binary.LittleEndian.Uint16(msg[6:]))
				if msg[1] == 1 && len(collected) == 0 {
					close(blocked)
					select {
					case <-resume:
					case <-ctx.Done():
						return
					}
				}
				if part == 0 {
					part = size
				}
				if part > size || uint32(len(collected))+part > size {
					return
				}
				data := make([]byte, part)
				_, err := io.ReadFull(out, data)
				if err != nil {
					return
				}
				collected = append(collected, data...)
				if uint32(len(collected)) == size {
					received <- string(collected)
					collected = nil
				}
			case 'F':
				if msg[6] == 2 {
					frame[6], frame[7] = 1, 128
				} else {
					frame[6], frame[7] = 0, 0
				}
				if msg[6] == 1 && !sent {
					data := []byte("回傳🍎")
					sent = true
					frame[0] = 'N'
					frame[6] = byte(len(data))
					if _, err := in.Write(frame[:8]); err != nil {
						return
					}
					if _, err := in.Write(data); err != nil {
						return
					}
					frame[6] = 0
					frame[7] = 0
					continue
				}
				if !initial && msg[2] == 0 {
					frame[0] = 'N'
					if _, err := in.Write(frame[:8]); err != nil {
						return
					}
					continue
				}
				initial = false
				frame[0] = 'F'
				for j := 8; j < len(frame); j++ {
					frame[j] += 35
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
		if f.Keyframe {
			select {
			case snapshots <- bytes.Clone(f.JPEG):
			default:
			}
		}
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
	// 使用相同的 YourDesk 原生 Sync，驗證新版與舊版能在同一連線切換。
	syncer := clipboard.New()
	var native clipboard.Desktop
	go native.Run(ctx, syncer, peer, func(clipboard.DesktopItem) error { return nil })
	for !syncer.DesktopReady() {
		select {
		case <-ctx.Done():
			t.Fatal("剪貼簿協商失敗")
		case <-time.After(20 * time.Millisecond):
		}
	}
	expect := func(want string) {
		t.Helper()
		select {
		case got := <-received:
			if got != want {
				t.Fatalf("剪貼簿內容不符，收到 %d，預期 %d", len(got), len(want))
			}
		case <-ctx.Done():
			t.Fatal("剪貼簿逾時")
		}
	}
	native.Local(clipboard.DesktopItem{Kind: "text", Data: []byte("本機原生")})
	expect("本機原生")
	var img bytes.Buffer
	shot := image.NewNRGBA(image.Rect(0, 0, 1024, 640))
	rand.New(rand.NewSource(17)).Read(shot.Pix)
	if err := png.Encode(&img, shot); err != nil {
		t.Fatal(err)
	}
	native.Local(clipboard.DesktopItem{Kind: "image", Data: img.Bytes()})
	// 超過原生剪貼簿顯示進度的 2 秒門檻，確認文字事件不會混入二進位通道。
	select {
	case <-blocked:
	case <-ctx.Done():
		t.Fatal("沒有開始傳圖")
	}
	for i := 0; i < 300; i++ {
		if err := peer.SendControl(p2p.Control{Type: "raw-key", RawKey: &rawkey.Event{Platform: "windows", Code: 30, Down: i%2 == 0}}); err != nil {
			t.Fatal(err)
		}
	}
	// 原生 Mac 在貼圖尚未完成時立即按下送出，兩組按鍵都必須等傳輸確認。
	syncer.Poll(true)
	for _, key := range []rawkey.Event{
		{Code: 55, Modifiers: 8, Down: true}, {Code: 9, Modifiers: 8, Down: true},
		{Code: 9, Modifiers: 8}, {Code: 55}, {Code: 36, Down: true}, {Code: 36},
	} {
		key.Platform = "darwin"
		if err := syncer.SendControl(p2p.Control{Type: "raw-key", RawKey: &key}); err != nil {
			t.Fatal(err)
		}
	}
	select {
	case <-time.After(2800 * time.Millisecond):
	case <-peer.Done():
		t.Fatal("圖片接收期間連線被關閉")
	}
	close(resume)
	for i := 0; i < 300; i++ {
		select {
		case got, ok := <-packets:
			if !ok || got != ([8]byte{'K', byte(1 - i%2), 30}) {
				t.Fatalf("圖片傳輸期間第 %d 筆輸入失序或中斷 %v", i, got)
			}
		case <-ctx.Done():
			t.Fatal("貼圖後輸入停滯")
		}
	}
	expect(base64.StdEncoding.EncodeToString(img.Bytes()))
	for _, want := range [][8]byte{{'K', 1, 29}, {'K', 1, 47}, {'K', 0, 47}, {'K', 0, 29}, {'K', 1, 28}, {'K', 0, 28}} {
		select {
		case got := <-packets:
			if got != want {
				t.Fatalf("貼圖與送出順序錯誤 %v，預期 %v", got, want)
			}
		case <-ctx.Done():
			t.Fatal("貼圖後送出逾時")
		}
	}
	send(p2p.Control{Type: "move", X: 1, Y: 0}, [8]byte{'P', 0, 63})
	name := t.TempDir() + "/測試.txt"
	data := bytes.Repeat([]byte("測試\x00"), 60000)
	if err := os.WriteFile(name, data, 0600); err != nil {
		t.Fatal(err)
	}
	native.Local(clipboard.DesktopItem{Kind: "files", Name: name})
	syncer.Poll(true)
	if err := syncer.SendControl(p2p.Control{Type: "raw-key", RawKey: &rawkey.Event{Platform: "darwin", Code: 9, Modifiers: 8, Down: true}}); err != nil {
		t.Fatal(err)
	}
	expect("測試.txt\x00" + string(data))
	deadline := time.After(9 * time.Second)
	last := 0
	for i := 0; i < 3; i++ {
		select {
		case data := <-snapshots:
			img, err := jpeg.Decode(bytes.NewReader(data))
			if err != nil {
				t.Fatal(err)
			}
			r, _, _, _ := img.At(0, 0).RGBA()
			got, want := int(r>>8), last+35
			if got < want-2 || (i > 0 && got > want+2) {
				t.Fatalf("第 %d 張補幀沒有讀取最新畫面，像素值 %d，預期 %d", i+1, got, want)
			}
			last = got
		case <-deadline:
			t.Fatalf("沒有主動補幀，僅收到 %d 張", i)
		}
	}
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

func TestClipboardParts(t *testing.T) {
	for _, chunk := range []bool{false, true} {
		data := bytes.Repeat([]byte{0x62}, 4<<20)
		var out bytes.Buffer
		err := publishClipboard(clipboard.DesktopItem{Kind: "image", Data: data}, chunk, func(part clipPart) error {
			n := len(part.name) + len(part.data)
			if part.header[1] != 2 || int(binary.LittleEndian.Uint32(part.header[2:])) != len(data)+14 || (chunk && (n > 32768 || int(binary.LittleEndian.Uint16(part.header[6:])) != n)) || (!chunk && binary.LittleEndian.Uint16(part.header[6:]) != 0) {
				t.Fatal("分段標頭不符")
			}
			out.WriteString(part.name)
			out.Write(part.data)
			return nil
		})
		if err != nil || !bytes.Equal(out.Next(14), []byte("clipboard.png\x00")) || !bytes.Equal(data, out.Bytes()) {
			t.Fatal("原圖附件內容不符", err)
		}
	}
}

func TestClipboardImageEncoding(t *testing.T) {
	const rawBlock = 3 * (32 << 10) / 4
	for _, size := range []int{1, 2, rawBlock - 1, rawBlock, rawBlock + 1, rawBlock + 2, rawBlock * 3, 2623310, 3144192} {
		data := make([]byte, size)
		rand.New(rand.NewSource(23)).Read(data)
		want := base64.StdEncoding.EncodeToString(data)
		for _, chunks := range []bool{true, false} {
			offset := 0
			err := publishClipboard(clipboard.DesktopItem{Kind: "image", Data: data}, chunks, func(p clipPart) error {
				n := len(p.data)
				part := int(binary.LittleEndian.Uint16(p.header[6:]))
				if p.header[0] != 'C' || p.header[1] != 1 || p.name != "" || int(binary.LittleEndian.Uint32(p.header[2:])) != len(want) ||
					n == 0 || offset+n > len(want) || string(p.data) != want[offset:offset+n] {
					t.Fatalf("圖片長度 %d，偏移 %d，資料不符", size, offset)
				}
				if chunks && len(want) > 32768 {
					if part != n || n > 32768 {
						t.Fatal("分段長度錯誤")
					}
				} else if part != 0 || n != len(want) {
					t.Fatal("未協商分段時須保留完整封包")
				}
				offset += n
				return nil
			})
			if err != nil || offset != len(want) {
				t.Fatalf("圖片傳送未完成 %d %v", offset, err)
			}
		}
	}
}

func BenchmarkClipboardImage(b *testing.B) {
	item := clipboard.DesktopItem{Kind: "image", Data: make([]byte, 2623310)}
	b.ReportAllocs()
	b.SetBytes(int64(len(item.Data)))
	for b.Loop() {
		if err := publishClipboard(item, true, func(clipPart) error { return nil }); err != nil {
			b.Fatal(err)
		}
	}
}
