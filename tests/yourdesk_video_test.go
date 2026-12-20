package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"os"
	"testing"
	"time"

	"yourdesk/internal/p2p"
	"yourdesk/internal/video"
)

func TestVideoStream(t *testing.T) {
	helper := os.Getenv("AOS_VIDEO_HELPER")
	if helper == "" {
		t.Skip("需指定 AOS_VIDEO_HELPER")
	}
	var e videoEncoder
	e.gop = 10
	if !e.start(helper, "--encode-h264") {
		t.Fatal("編碼程序啟動失敗")
	}
	defer e.close()
	var s screen
	if !s.h264.start(helper, "--decode-h264") {
		t.Fatal("解碼程序啟動失敗")
	}
	defer s.h264.close()
	var inter bool
	for i := 0; i < 25; i++ {
		w, h := 640, 360
		if i >= 16 {
			w, h = 800, 450
		}
		rgb := make([]byte, w*h*3)
		for p := 0; p < len(rgb); p += 3 {
			rgb[p] = 220
			rgb[p+1] = byte(i)
			rgb[p+2] = 20
		}
		e.force = i == 0 || i == 12
		wire, key, backend := e.encode(rgb, uint16(w), uint16(h))
		if wire == nil {
			t.Fatalf("第 %d 幀編碼失敗", i)
		}
		actual, err := video.IsKeyframe(video.WireH264, wire)
		if err != nil || actual != key || ((e.force || i == 16) && !key) {
			t.Fatalf("第 %d 幀與原生協定不符 %v", i, err)
		}
		if !key {
			inter = true
		}
		frame := p2p.Frame{Sequence: uint64(i + 1), Width: uint32(w), Height: uint32(h), Keyframe: key, Codec: 1, JPEG: wire}
		var out bytes.Buffer
		if err = s.draw(bufio.NewWriter(&out), frame); err != nil {
			t.Fatalf("第 %d 幀 %v", i, err)
		}
		data := out.Bytes()
		if !s.ready || len(data) < 40+w*h*4 {
			t.Fatal("缺少影格")
		}
		pixel := data[len(data)-20-w*h*4:][:4]
		flag := binary.LittleEndian.Uint32(data[len(data)-12:])
		if pixel[0] > 40 || pixel[1] > 50 || pixel[2] < 190 || pixel[3] != 0 || flag&16 == 0 {
			t.Fatalf("畫素或狀態不符 %v %v", pixel, flag)
		}
		if i == 0 {
			t.Logf("編碼器 %d，解碼器 %d", backend, (flag>>2)&3)
		}
	}
	if !inter {
		t.Fatal("未傳送預測幀")
	}
}
func TestVideoBadPacket(t *testing.T) {
	for _, data := range [][]byte{nil, {2}, {2, 0, 0, 0, 0}, {2, 255, 255, 255, 255, 7}, {2, 0, 0, 0, 1, 7, 0, 0, 0, 1, 8}} {
		if buf, _ := annexB(data); buf != nil {
			t.Fatal("接受不完整封包")
		}
	}
}

func TestVideoRecovery(t *testing.T) {
	helper := os.Getenv("AOS_VIDEO_HELPER")
	if helper == "" {
		t.Skip("需指定 AOS_VIDEO_HELPER")
	}
	var e videoEncoder
	var s screen
	e.gop = 10
	if !e.start(helper, "--encode-h264") {
		t.Fatal("無法啟動編碼器")
	}
	defer e.close()
	if !s.h264.start(helper, "--decode-h264") {
		t.Fatal("無法啟動解碼器")
	}
	defer s.h264.close()
	for i := 1; i <= 5; i++ {
		e.force = i == 4
		data, key, _ := e.encode(make([]byte, 640*360*3), 640, 360)
		if len(data) == 0 || key != (i == 1 || i == 4) {
			t.Fatal("關鍵幀時序不符", i)
		}
		if i == 2 {
			continue
		}
		var out bytes.Buffer
		err := s.draw(bufio.NewWriter(&out), p2p.Frame{Width: 640, Height: 360, Sequence: uint64(i), Codec: 1, JPEG: data, Keyframe: key})
		if err != nil {
			t.Fatal(err)
		}
		if i == 3 {
			if s.ready || out.Len() != 0 {
				t.Fatal("漏幀後不應輸出預測幀")
			}
		} else if !s.ready || out.Len() < 640*360*4 {
			t.Fatal("未恢復完整畫面", i)
		}
	}
}

func TestVideoPacing(t *testing.T) {
	var p capturePacer
	start := time.Unix(10, 0)
	check := func(at, cost time.Duration, changed, h264, dropped bool, want time.Duration) {
		t.Helper()
		begin := start.Add(at)
		if got := p.next(begin, begin.Add(cost), changed, h264, dropped); got != want {
			t.Fatalf("時間 %v，等待 %v，預期 %v", at, got, want)
		}
	}
	const ms = time.Millisecond
	check(0, 5*ms, true, true, false, time.Second/30-5*ms)
	check(40*ms, 0, true, false, false, time.Second/15)
	check(120*ms, 0, true, true, true, time.Second/15)
	check(200*ms, 0, true, true, false, time.Second/15)
	check(1300*ms, 0, true, true, false, time.Second/30)
	check(1400*ms, 0, false, true, false, time.Second/30)
	check(2*time.Second, 0, false, true, false, 125*ms)
	if d, ok := p.wake(start.Add(2090 * ms)); !ok || d != ms {
		t.Fatal("輸入未喚醒擷取")
	}
	if _, ok := p.wake(start.Add(2091 * ms)); ok {
		t.Fatal("重複喚醒")
	}
	check(2100*ms, 100*ms, true, true, false, ms)
	check(2210*ms, 0, true, true, false, time.Second/30)
}

func TestVideoHEVCWire(t *testing.T) {
	var encoder videoEncoder
	encoder.hevc = true
	nal := func(kind byte) []byte { return []byte{0, 0, 0, 1, kind << 1, 1, 0x80} }
	params := append(append(nal(32), nal(33)...), nal(34)...)
	for _, kind := range []byte{19, 1, 21} {
		raw := nal(kind)
		if kind == 19 {
			raw = append(bytes.Clone(params), raw...)
		}
		wire, key := encoder.pack(raw)
		actual, err := video.IsKeyframe(video.WireHEVC, wire)
		if err != nil || actual != key || key != (kind != 1) {
			t.Fatalf("HEVC 關鍵幀 %d %v", kind, err)
		}
		annex, idr := videoAnnexB(wire, true)
		if idr != key || !bytes.Equal(annex, append(bytes.Clone(params), nal(kind)...)) {
			t.Fatal("HEVC 參數集或影格不符")
		}
		if bad, _ := videoAnnexB(wire[:len(wire)-1], true); bad != nil {
			t.Fatal("接受截短 HEVC")
		}
		if bad, _ := videoAnnexB(wire, false); bad != nil {
			t.Fatal("HEVC 被誤判為 H.264")
		}
	}
}

func TestVideoDamage(t *testing.T) {
	s := hostStream{width: 4, height: 3, rgb: bytes.Repeat([]byte{7}, 36)}
	var data bytes.Buffer
	rect := func(x, y, w, h uint16, c byte) {
		binary.Write(&data, binary.LittleEndian, [4]uint16{x, y, w, h})
		data.Write(bytes.Repeat([]byte{c}, int(w)*int(h)*3))
	}
	rect(1, 0, 2, 2, 8)
	rect(0, 1, 4, 2, 9)
	if err := s.updateVideo(&data, 2); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(s.rgb[:12], []byte{7, 7, 7, 8, 8, 8, 8, 8, 8, 7, 7, 7}) || !bytes.Equal(s.rgb[12:], bytes.Repeat([]byte{9}, 24)) {
		t.Fatal("區塊覆寫或跨列錯誤")
	}
	rect(3, 0, 2, 2, 5)
	if s.updateVideo(&data, 1) == nil {
		t.Fatal("超出畫面")
	}
	data.Reset()
	rect(1, 1, 2, 1, 4)
	data.Truncate(data.Len() - 1)
	if s.updateVideo(&data, 1) == nil {
		t.Fatal("未拒絕截斷區塊")
	}
	for _, f := range []struct {
		force bool
		w     uint16
		want  byte
	}{{true, 5, 1}, {false, 5, 1}} {
		s.lastEncoder = 3
		s.encoder.gop = 10
		var in, out bytes.Buffer
		in.Write([]byte{'D', 1, byte(f.w), 0, 3, 0, 0, 0})
		if _, err := s.capture(desktopHost{input: &in, output: &out}, nil, f.force); err == nil || out.Bytes()[1] != f.want {
			t.Fatal("重建或變更尺寸時不可使用舊底圖")
		}
	}
}

func TestVideoReferenceRefresh(t *testing.T) {
	s := hostStream{width: 4, height: 4, rgb: make([]byte, 48)}
	s.encoder.gop = 10
	for _, step := range []struct {
		encoder byte
		want    byte
		force   byte
	}{{0, 0, 1}, {1, 0, 1}, {3, 1, 0}, {6, 1, 0}} {
		s.lastEncoder = step.encoder
		var out bytes.Buffer
		// 送出要求後模擬來源中斷，只檢查要求與強制 IDR 旗標。
		_, err := s.capture(desktopHost{input: bytes.NewReader(nil), output: &out}, nil, true)
		if err == nil || !s.encoder.force || out.Bytes()[1] != step.want || out.Bytes()[2] != step.force {
			t.Fatal("本機底圖與編碼器參考幀狀態不符", out.Bytes())
		}
	}
}

func TestSnapshotReadsDesktopAfterIdle(t *testing.T) {
	for _, backend := range []byte{1, 2, 4, 6, 7} {
		s := hostStream{lastEncoder: backend, nextSnapshot: time.Now().Add(-time.Second)}
		if backend != 1 {
			s.encoder.gop = 10
		}
		var out bytes.Buffer
		_, err := s.capture(desktopHost{input: bytes.NewReader(nil), output: &out}, nil, false)
		if err == nil || out.Len() != 8 || out.Bytes()[2] != 1 || (backend != 1 && !s.encoder.force) || s.nextSnapshot.After(time.Now()) {
			t.Fatalf("編碼器 %d 未重新擷取或讀取失敗後延遲重試", backend)
		}
	}
}
