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
		peer, err := p2p.NewHost(ctx, client, func(event p2p.Control) {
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
				if got.Load() == left|right|up|down|key {
					screen = after
					if !verified {
						fmt.Println("原生 YourDesk Host 收到雙向滾輪、左右鍵及鍵盤事件")
						verified = true
					}
				}
				sequence++
				_ = peer.SendFrame(p2p.Frame{Sequence: sequence, Width: 320, Height: 240, Keyframe: true, JPEG: screen})
			}
		}
	})
	if err != nil {
		panic(err)
	}
}
