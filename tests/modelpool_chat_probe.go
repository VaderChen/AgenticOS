//go:build linux

// 供離線模型池測試使用。只有私有 Unix socket 回報引擎 PID 與實際啟動參數。
package main

import (
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"strings"
)

func main() {
	if len(os.Args) > 1 && os.Args[1] == "--standalone" {
		// 離線容器內模擬獨立服務。狀態查詢與實際卸載之間也可能有新工作。
		http.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
			if r.Header.Get("Authorization") != "Bearer "+strings.Repeat("a", 64) {
				http.Error(w, "unauthorized", http.StatusUnauthorized)
				return
			}
			mode, _ := os.ReadFile("/tmp/standalone-mode")
			status, active := "", 0
			if string(mode) == "busy" {
				active = 1
			}
			switch {
			case r.Method == "GET" && r.RequestURI == "/v1/status":
			case r.Method == "POST" && r.RequestURI == "/v1/unload?wait=0":
				if err := os.WriteFile("/tmp/standalone-attempt", mode, 0600); err != nil {
					log.Fatal(err)
				}
				if string(mode) == "race" {
					http.Error(w, "busy", http.StatusConflict)
					return
				}
				status = "unloaded"
			default:
				http.NotFound(w, r)
				return
			}
			fmt.Fprintf(w, `{"service":"strata","auto_load":true,"loaded":true,"status":%q,"activity":{"in_flight":%d}}`, status, active)
		})
		log.Fatal(http.ListenAndServe("127.0.0.1:17865", nil))
	}
	if len(os.Args) < 3 || os.Args[1] != "--host" {
		log.Fatal("缺少測試 socket")
	}
	listener, err := net.Listen("unix", os.Args[2])
	if err != nil {
		log.Fatal(err)
	}
	http.HandleFunc("/health", func(w http.ResponseWriter, _ *http.Request) {
		fmt.Fprint(w, "ok")
	})
	http.HandleFunc("/v1/chat/completions", func(w http.ResponseWriter, r *http.Request) {
		// 代理關閉連線重用。先收完請求，避免寫入尚未完成就回覆並關閉 socket。
		if body, err := io.ReadAll(io.LimitReader(r.Body, 3)); err != nil || string(body) != "{}" {
			http.Error(w, "測試請求不完整", http.StatusBadRequest)
			return
		}
		fmt.Fprintf(w, "%d %s\n", os.Getpid(), strings.Join(os.Args[3:], " "))
	})
	log.Fatal(http.Serve(listener, nil))
}
