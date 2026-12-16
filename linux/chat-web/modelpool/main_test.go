//go:build linux

package main

import (
	"context"
	"math"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func TestPlacement(t *testing.T) {
	for _, v := range []struct {
		same       bool
		free, need int
		want       bool
	}{
		{true, 1, 8000, false}, {false, 8000, 8000, false}, {false, 20000, 8000, false}, {false, 700, 8000, true}, {false, -1, 8000, false},
	} {
		if evict(v.same, v.free, v.need) != v.want {
			t.Fatal(v)
		}
	}
	e := engine{key: "abc", cmd: &exec.Cmd{}, done: make(chan struct{})}
	if warm, _, err := prepare(t.Context(), &e, nil, "abc", 8192, 6144); !warm || err != nil {
		t.Fatal("同模型未重用")
	}
}
func TestNoLoad(t *testing.T) {
	p := pool{token: "local", gate: make(chan struct{}, 1)}
	for path, code := range map[string]int{"/health": 200, "/v1/chat/completions": 401} {
		w := httptest.NewRecorder()
		p.chat(w, httptest.NewRequest("GET", path, nil))
		if w.Code != code || p.text.cmd != nil {
			t.Fatal(path, w.Code)
		}
	}
}

func TestModelsWithoutLoading(t *testing.T) {
	p := pool{token: "local", alias: "test-model"}
	r := httptest.NewRequest("GET", "/v1/models", nil)
	r.Header.Set("Authorization", "Bearer local")
	w := httptest.NewRecorder()
	p.chat(w, r)
	if w.Code != 200 || !strings.Contains(w.Body.String(), "test-model") || p.text.cmd != nil {
		t.Fatal(w.Code)
	}
}

func TestKeepResidentOnRefusedSwitch(t *testing.T) {
	dir := t.TempDir()
	t.Setenv("PATH", dir)
	t.Setenv("CUDA_VISIBLE_DEVICES", "0")
	if err := os.WriteFile(filepath.Join(dir, "nvidia-smi"), []byte("#!/bin/sh\necho '0, GPU-ab12, 512, 2048'\n"), 0700); err != nil {
		t.Fatal(err)
	}
	resident := func(key string) *engine {
		cmd := exec.Command("/bin/sleep", "30")
		if err := cmd.Start(); err != nil {
			t.Fatal(err)
		}
		e := &engine{key: key, cmd: cmd, done: make(chan struct{})}
		go func() { cmd.Wait(); close(e.done) }()
		t.Cleanup(e.close)
		return e
	}
	e, other := resident("old"), resident("text")
	ctx, cancel := context.WithCancel(t.Context())
	cancel()
	if _, _, err := prepare(ctx, e, other, "new", 4096, 2048); err != context.Canceled {
		t.Fatal(err)
	}
	// 即使測試機安裝了預算工具，這個權重仍會超過主記憶體上限。
	const weights = math.MaxInt - imageWorkspaceMiB
	if _, _, err := prepare(t.Context(), e, other, "new", weights+imageWorkspaceMiB, weights); err != errImageCapacity {
		t.Fatal(err)
	}
	if !e.alive() || !other.alive() || e.key != "old" {
		t.Fatal("切換失敗不應卸載")
	}
}
