package main

import (
	"bytes"
	"errors"
	"image"
	"image/color"
	"image/png"
	"io"
)

// 在非特權圖片子程序縮圖。先限制像素數，避免異常圖片佔滿記憶體。
func thumbnail(src io.Reader, dst io.Writer) error {
	// 解碼與尺寸檢查使用同一份內容。
	data, err := io.ReadAll(io.LimitReader(src, 32<<20))
	if err != nil {
		return err
	}
	cfg, err := png.DecodeConfig(bytes.NewReader(data))
	if err != nil || cfg.Width > 4096 || cfg.Height > 4096 {
		return errors.New("size")
	}
	img, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return err
	}
	w, h := cfg.Width, cfg.Height
	edge := max(128, w, h)
	tw, th := max(1, (w*128+edge/2)/edge), max(1, (h*128+edge/2)/edge)
	out := image.NewRGBA(image.Rect(0, 0, tw, th))
	for y := 0; y < th; y++ {
		for x := 0; x < tw; x++ {
			var r, g, b, a, n uint64
			for j := y * h / th; j < (y+1)*h/th; j++ {
				for i := x * w / tw; i < (x+1)*w/tw; i++ {
					rr, gg, bb, aa := img.At(i, j).RGBA()
					r += uint64(rr)
					g += uint64(gg)
					b += uint64(bb)
					a += uint64(aa)
					n += 257
				}
			}
			out.SetRGBA(x, y, color.RGBA{R: uint8(r / n), G: uint8(g / n), B: uint8(b / n), A: uint8(a / n)})
		}
	}
	return png.Encode(dst, out)
}
