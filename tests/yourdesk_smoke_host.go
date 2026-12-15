// YourDesk 官方配對與 WebRTC 程式的隔離測試主機，只監聽本機回送位址。
// 此檔須建置在 yourdesk 下的測試模組，讓 Go 可載入上游 internal 套件。
package main

import (
	"bytes"
	"context"
	"fmt"
	"image"
	"image/color"
	"image/draw"
	"image/jpeg"
	"os"
	"sync/atomic"
	"time"

	"yourdesk/internal/p2p"
	"yourdesk/internal/security"
	"yourdesk/internal/signaling"
)

func makeJPEG(value color.RGBA) []byte {
	canvas := image.NewRGBA(image.Rect(0, 0, 320, 240))
	draw.Draw(canvas, canvas.Bounds(), &image.Uniform{C: value}, image.Point{}, draw.Src)
	var output bytes.Buffer
	if err := jpeg.Encode(&output, canvas, &jpeg.Options{Quality: 95}); err != nil {
		panic(err)
	}
	return output.Bytes()
}

func main() {
	const password = "agenticos-fixture-only"
	secret, err := security.DecodeSecret(password)
	if err != nil {
		panic(err)
	}
	ctx, stop := context.WithTimeout(context.Background(), 40*time.Second)
	defer stop()
	before := makeJPEG(color.RGBA{R: 0x28, G: 0x5a, B: 0x82, A: 255})
	after := makeJPEG(color.RGBA{R: 0x34, G: 0x80, B: 0x48, A: 255})
	const (
		left = 1 << iota
		right
		up
		down
		key
	)
	err = signaling.ListenDirect(ctx, "127.0.0.1:47823", secret, func(ctx context.Context, client *signaling.Client) {
		var got atomic.Uint32
		var selected atomic.Uint32
		var request atomic.Uint64
		multi := os.Getenv("YOURDESK_TEST_DISPLAYS") == "2"
		single := os.Getenv("YOURDESK_TEST_DISPLAYS") == "1"
		peer, err := p2p.NewHost(ctx, client, func(event p2p.Control) {
			if single && event.Type == "key" && event.Key == "a" && event.Down && event.Display != nil && *event.Display == 0 {
				fmt.Println("單螢幕收到舊版按鍵")
			}
			if multi && event.Type == "display-select" && event.Display != nil && *event.Display == 1 {
				selected.Store(1)
				request.Store(event.DisplayRequest)
				return
			}
			if multi && event.Type == "key" && event.Key == "b" && event.Down {
				if event.Display == nil || *event.Display != 1 || selected.Load() != 1 {
					panic("按鍵送往錯誤螢幕")
				}
				fmt.Println("第二螢幕收到指定按鍵")
			}
			switch {
			case event.Type == "button" && event.Down && event.Button == 1:
				got.Or(left)
			case event.Type == "button" && event.Down && event.Button == 2:
				got.Or(right)
			case event.Type == "wheel" && event.Delta > 0:
				got.Or(up)
			case event.Type == "wheel" && event.Delta < 0:
				got.Or(down)
			case event.Type == "key" && event.Key == "a" && event.Down:
				got.Or(key)
			}
		})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			return
		}
		defer peer.Close()
		_ = peer.RegisterCommand("video.keyframe", func(context.Context) (any, error) {
			fmt.Println("收到完整畫面請求")
			return map[string]bool{"requested": true}, nil
		})
		tick := time.NewTicker(80 * time.Millisecond)
		defer tick.Stop()
		var sequence uint64
		verified := false
		for {
			select {
			case <-ctx.Done():
				return
			case <-peer.Done():
				return
			case <-tick.C:
				if !peer.Connected() {
					continue
				}
				screen := before
				display := int(selected.Load())
				if single {
					_ = peer.SendControl(p2p.Control{Type: "displays", Display: &display, DisplayCount: 1})
				}
				if multi {
					_ = peer.SendControl(p2p.Control{Type: "displays", Display: &display, DisplayCount: 2, DisplayRequest: request.Load()})
					if display == 1 {
						screen = after
						// 模擬切換後才抵達的舊回報與舊影格。
						previous := 0
						_ = peer.SendControl(p2p.Control{Type: "displays", Display: &previous, DisplayCount: 2})
						sequence++
						_ = peer.SendFrame(p2p.Frame{Display: 0, Sequence: sequence, Width: 320, Height: 240, Keyframe: true, JPEG: before})
					}
				}
				if got.Load() == left|right|up|down|key {
					screen = after
					if !verified {
						fmt.Println("原生 YourDesk Host 收到雙向滾輪、左右鍵及鍵盤事件")
						verified = true
					}
				}
				sequence++
				_ = peer.SendFrame(p2p.Frame{Display: display, Sequence: sequence, Width: 320, Height: 240, Keyframe: true, JPEG: screen})
			}
		}
	})
	if err != nil {
		panic(err)
	}
}
