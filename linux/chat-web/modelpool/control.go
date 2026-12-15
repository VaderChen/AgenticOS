//go:build linux

package main

import (
	"encoding/json"
	"net/http"
	"strconv"
	"strings"
)

// 模型池由 CUDA0 啟動。與單次生圖相同，只在能唯一辨識首張可見卡時採用其讀值。
func selectedMiB(report, visible string, specified bool) int {
	id, _, _ := strings.Cut(visible, ",")
	id = strings.TrimSpace(id)
	prefix, byUUID := strings.CutPrefix(id, "GPU-")
	index, err := strconv.ParseUint(id, 10, 32)
	if specified && ((!byUUID && err != nil) || (byUUID && prefix == "")) {
		return -1
	}
	selected := -1
	for _, line := range strings.Split(report, "\n") {
		if strings.TrimSpace(line) == "" {
			continue
		}
		fields := strings.Split(line, ",")
		if len(fields) != 3 {
			return -1
		}
		n, err := strconv.ParseUint(strings.TrimSpace(fields[0]), 10, 32)
		uuid, ok := strings.CutPrefix(strings.TrimSpace(fields[1]), "GPU-")
		if err != nil || !ok || uuid == "" {
			return -1
		}
		if specified && ((byUUID && !strings.HasPrefix(uuid, prefix)) || (!byUUID && n != index)) {
			continue
		}
		free, err := strconv.Atoi(strings.TrimSpace(fields[2]))
		if err != nil || free < 0 || selected >= 0 {
			return -1
		}
		selected = free
	}
	return selected
}

// 此入口僅註冊在驗證桌面 UID 的 Unix socket，不提供給對外 API。
func (p *pool) local(w http.ResponseWriter, r *http.Request) {
	if r.URL.Path == "/render" {
		p.render(w, r)
		return
	}
	target := ""
	switch {
	case r.Method == "GET" && r.URL.Path == "/pool":
	case r.Method == "POST" && strings.HasPrefix(r.URL.Path, "/pool/release/"):
		target = strings.TrimPrefix(r.URL.Path, "/pool/release/")
		if target != "text" && target != "image" && target != "all" {
			http.Error(w, "無效的模型類別", 400)
			return
		}
	default:
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	released := []string{}
	result := map[string]any{"device": p.device, "busy": false, "free_mib": nil}
	// 不把卸載排在使用者工作後面，以免事後卸載另一個剛載入的模型。
	select {
	case p.gate <- struct{}{}:
		if r.Context().Err() != nil {
			<-p.gate
			return
		}
		for _, item := range []struct {
			name string
			e    *engine
		}{{"text", &p.text}, {"image", &p.image}} {
			live := item.e.alive()
			if live && (target == "all" || target == item.name) {
				item.e.close()
				released = append(released, item.name)
				live = false
			}
			result[item.name] = nil
			if live {
				result[item.name] = item.e.name
			}
		}
		<-p.gate
		if free := freeMiB(); free >= 0 {
			result["free_mib"] = free
		}
	default:
		result["busy"] = true
	}
	result["released"] = released
	json.NewEncoder(w).Encode(result)
}
