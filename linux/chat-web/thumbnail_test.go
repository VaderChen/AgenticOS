package main

import (
	"bytes"
	"image"
	"image/png"
	"io"
	"testing"
)

func TestThumbnail(t *testing.T) {
	for _, c := range [][4]int{{640, 384, 128, 77}, {384, 640, 77, 128}, {512, 512, 128, 128}, {16, 8, 16, 8}} {
		var src, dst bytes.Buffer
		if e := png.Encode(&src, image.NewRGBA(image.Rect(0, 0, c[0], c[1]))); e != nil {
			t.Fatal(e)
		}
		if e := thumbnail(&src, &dst); e != nil {
			t.Fatal(e)
		}
		cfg, e := png.DecodeConfig(&dst)
		if e != nil || cfg.Width != c[2] || cfg.Height != c[3] {
			t.Fatal(cfg, e)
		}
	}
	if thumbnail(bytes.NewReader(nil), io.Discard) == nil {
		t.Fatal("invalid png")
	}
}
func TestInvalidEdit(t *testing.T) {
	for _, q := range []request{{Op: "delete", Thread: "abc"}, {Op: "rename", Thread: "abc", Text: "a\nb"}, {Op: "send", Mode: "chat", Text: "test", Effort: "invalid"}, {Op: "thumbnail", File: "../bad"}} {
		if agent(q).Status != 400 {
			t.Fatal(q.Op)
		}
	}
}
