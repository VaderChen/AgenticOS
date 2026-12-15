package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"fmt"
	"image"
	"image/jpeg"
	"os"
	"path/filepath"
	"testing"
	"yourdesk/internal/p2p"
)

// 用可控的子程序檢查完整回覆、部分回覆與解碼器異常退出。
func TestJPEGWorker(t *testing.T) {
	var input bytes.Buffer
	if err := jpeg.Encode(&input, image.NewRGBA(image.Rect(0, 0, 512, 512)), nil); err != nil {
		t.Fatal(err)
	}
	frame := p2p.Frame{Width: 512, Height: 512, Keyframe: true, JPEG: input.Bytes()}
	for _, tc := range []struct {
		name, reply string
		flag        uint32
	}{
		{"vaapi", "printf '\\001\\000\\000\\000'; head -c 1048576 /dev/zero", 4},
		{"nvdec", "printf '\\002\\000\\000\\000'; head -c 1048576 /dev/zero", 8},
		{"short", "printf '\\001\\000\\000\\000abcd'", 0},
		{"invalid", "printf '\\003\\000\\000\\000'", 0},
		{"exit", "exit 1", 0},
	} {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "decoder")
			script := "#!/bin/sh\nhead -c " + fmt.Sprint(12+input.Len()) + " >/dev/null\n" + tc.reply + "\n"
			if err := os.WriteFile(path, []byte(script), 0700); err != nil {
				t.Fatal(err)
			}
			var s screen
			if !s.decoder.start(path) {
				t.Fatal("無法啟動測試程序")
			}
			defer s.decoder.close()
			var output bytes.Buffer
			if err := s.draw(bufio.NewWriter(&output), frame); err != nil {
				t.Fatal(err)
			}
			data := output.Bytes()
			if len(data) != 3*20+512*512*4 || binary.LittleEndian.Uint32(data[len(data)-12:]) != tc.flag || s.decoder.disabled != (tc.flag == 0) {
				t.Fatal("影格狀態不符")
			}
			if !bytes.Equal(data[40:len(data)-20], make([]byte, 512*512*4)) {
				t.Fatal("影格遭到部分寫入")
			}
		})
	}
	var small videoWorker
	if p, _ := small.decode(nil, 320, 240, false); p != nil || small.disabled || small.cmd != nil {
		t.Fatal("局部更新不應啟動解碼程序")
	}
}
