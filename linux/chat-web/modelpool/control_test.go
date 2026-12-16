//go:build linux

package main

import (
	"encoding/json"
	"net/http/httptest"
	"os/exec"
	"testing"
)

func TestSelectedMiB(t *testing.T) {
	one := "0, GPU-ab12, 1024\n"
	both := one + "1, GPU-ab34, 8192\n"
	for _, c := range []struct {
		report, visible string
		specified       bool
		want            int
	}{
		{one, "", false, 1024}, {both, "", false, -1}, {both, "1,0", true, 8192}, {both, "GPU-ab1", true, 1024},
		{both, "GPU-ab", true, -1}, {both, "GPU-", true, -1}, {one, "", true, -1}, {both, "-1", true, -1},
		{both, "2", true, -1}, {both, "0", true, 1024}, {one + one, "0", true, -1}, {"0, GPU-ab, N/A", "", false, -1},
		{"0, GPU-ab, 0", "", false, 0}, {"0, GPU-ab, -2", "", false, -1}, {"0, GPU-ab", "", false, -1},
	} {
		if got := selectedMemory(c.report, c.visible, c.specified).free; got != c.want {
			t.Fatalf("%+v 得到 %d", c, got)
		}
	}
}

func TestSelectedCapacity(t *testing.T) {
	both := "0, GPU-ab12, 16384, 24576\n1, GPU-ab34, 512, 2048\n"
	for _, c := range []struct {
		report, visible string
		want            gpuMemory
	}{
		{both, "GPU-ab3", gpuMemory{512, 2048}},
		{both, "1,0", gpuMemory{512, 2048}},
		{both, "GPU-ab", unknownMemory},
		{"0,GPU-ab,1024", "0", gpuMemory{1024, -1}},
		{"0,GPU-ab,1024,N/A", "0", gpuMemory{1024, -1}},
		{"0,GPU-ab,1024,512", "0", gpuMemory{1024, -1}},
		{"0,GPU-ab,0,8192", "0", gpuMemory{0, 8192}},
	} {
		if got := selectedMemory(c.report, c.visible, true); got != c.want {
			t.Fatalf("%+v 得到 %+v", c, got)
		}
	}
}

func TestPoolControlBusy(t *testing.T) {
	p := pool{gate: make(chan struct{}, 1), token: "test"}
	p.gate <- struct{}{}
	p.text = engine{cmd: &exec.Cmd{}, done: make(chan struct{}), name: "test"}
	for path, method := range map[string]string{"/pool": "GET", "/pool/release/all": "POST"} {
		w := httptest.NewRecorder()
		r := httptest.NewRequest(method, path, nil)
		p.local(w, r)
		var got struct {
			Busy     bool
			Released []string
		}
		if w.Code != 200 || json.Unmarshal(w.Body.Bytes(), &got) != nil || !got.Busy || len(got.Released) > 0 || !p.text.alive() {
			t.Fatal(w.Body.String())
		}
		w = httptest.NewRecorder()
		r.Header.Set("Authorization", "Bearer test")
		p.chat(w, r)
		if w.Code != 404 {
			t.Fatal(w.Code)
		}
	}
	<-p.gate
	for method, path := range map[string]string{"GET": "/pool/release/all", "POST": "/pool/release/other"} {
		w := httptest.NewRecorder()
		p.local(w, httptest.NewRequest(method, path, nil))
		if w.Code < 400 || !p.text.alive() {
			t.Fatal(w.Code)
		}
	}
}

func TestReleaseOnlyImage(t *testing.T) {
	t.Setenv("PATH", t.TempDir())
	p := pool{gate: make(chan struct{}, 1)}
	start := func(e *engine, name string) {
		cmd := exec.Command("/bin/sleep", "30")
		if err := cmd.Start(); err != nil {
			t.Fatal(err)
		}
		e.name, e.cmd, e.done = name, cmd, make(chan struct{})
		go func() { cmd.Wait(); close(e.done) }()
		t.Cleanup(e.close)
	}
	start(&p.text, "dialog")
	start(&p.image, "picture")
	w := httptest.NewRecorder()
	p.local(w, httptest.NewRequest("POST", "/pool/release/image", nil))
	var got struct {
		Text     string
		Image    *string
		Released []string
	}
	if json.Unmarshal(w.Body.Bytes(), &got) != nil || got.Text != "dialog" || got.Image != nil || len(got.Released) != 1 || got.Released[0] != "image" || !p.text.alive() || p.image.alive() {
		t.Fatal(w.Body.String())
	}
}
