//go:build linux

package main

import (
	"net/http/httptest"
	"os/exec"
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
	if warm, _ := prepare(&e, nil, "abc", 8192); !warm {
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
