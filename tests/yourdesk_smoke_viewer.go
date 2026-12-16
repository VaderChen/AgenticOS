// 以原版 YourDesk 的 Viewer 連到隔離測試環境，驗證 AgenticOS 被控端。
package main

import (
	"bytes"
	"context"
	"fmt"
	"image/jpeg"
	"io"
	"os"
	"time"

	"yourdesk/internal/p2p"
	"yourdesk/internal/rawkey"
	"yourdesk/internal/security"
	"yourdesk/internal/signaling"
)

func checkColor(frame p2p.Frame, expected [3]int) bool {
	img, err := jpeg.Decode(bytes.NewReader(frame.JPEG))
	if err != nil {
		return false
	}
	r, g, b, _ := img.At(3, 3).RGBA()
	for i, c := range [...]uint32{r, g, b} {
		delta := int(c>>8) - expected[i]
		if delta > 3 || delta < -3 {
			return false
		}
	}
	return true
}

func main() {
	var config [25]byte
	if _, err := io.ReadFull(os.Stdin, config[:]); err != nil {
		panic(err)
	}
	secret, err := security.DecodeSecret(string(config[:24]))
	clear(config[:])
	if err != nil {
		panic(err)
	}
	defer clear(secret)
	ctx, cancel := context.WithTimeout(context.Background(), 28*time.Second)
	defer cancel()
	var sock *signaling.Client
	for attempt := 0; attempt < 50; attempt++ {
		sock, err = signaling.DialDirect(ctx, "127.0.0.1:47823", secret)
		if err == nil {
			break
		}
		time.Sleep(100 * time.Millisecond)
	}
	if err != nil {
		panic(err)
	}
	defer sock.Close()
	returned := make(chan string, 1)
	keyboard := make(chan struct{}, 1)
	frames := make(chan p2p.Frame, 8)
	peer, err := p2p.NewViewer(ctx, sock, func(frame p2p.Frame) {
		select {
		case frames <- frame:
		default:
		}
	}, func(c p2p.Control) {
		if c.Type == "clipboard-text" {
			returned <- string(c.Clipboard)
		}
		if c.Type == "keyboard-capabilities" && c.Platform == "linux" {
			select {
			case keyboard <- struct{}{}:
			default:
			}
		}
	})
	if err != nil {
		panic(err)
	}
	defer peer.Close()
	var pressed bool
	var received int
	for {
		select {
		case <-ctx.Done():
			panic(fmt.Sprintf("沒有收到預期的 AgenticOS 畫面（收到 %d 幀，已送出按鍵：%t）", received, pressed))
		case <-peer.Done():
			panic("YourDesk 分享提前結束")
		case frame := <-frames:
			received++
			if !pressed && frame.Keyframe && checkColor(frame, [3]int{40, 90, 130}) {
				select {
				case <-keyboard:
				case <-ctx.Done():
					panic("未收到鍵盤能力")
				}
				for _, event := range []p2p.Control{
					{Type: "clipboard-capabilities"},
					{Type: "clipboard-text", Clipboard: []byte("原生端🍎")},
					{Type: "button", Button: 1, X: 0.10, Y: 0.10, Down: true},
					{Type: "raw-key", RawKey: &rawkey.Event{Platform: "darwin", Code: 0, Down: true}},
				} {
					if err := peer.SendControl(event); err != nil {
						panic(err)
					}
				}
				pressed = true
			} else if pressed && !frame.Keyframe && frame.X == 16 && frame.Y == 24 && checkColor(frame, [3]int{52, 128, 72}) {
				select {
				case data := <-returned:
					if data != "桌面端🖥" {
						panic(data)
					}
				case <-ctx.Done():
					panic("未收到桌面文字")
				}
				// 刻意讓按鍵維持按下。原生桌面應在斷線時清理狀態。
				fmt.Println("YourDesk Viewer 驗證 AgenticOS 首張畫面與局部 JPEG 更新")
				return
			}
		}
	}
}
