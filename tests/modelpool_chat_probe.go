//go:build linux

// 供離線模型池測試使用。只在私有 Unix socket 回報引擎 PID 與實際啟動參數。
package main

import (
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"strings"
)

func main() {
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
	http.HandleFunc("/v1/chat/completions", func(w http.ResponseWriter, _ *http.Request) {
		fmt.Fprintf(w, "%d %s\n", os.Getpid(), strings.Join(os.Args[3:], " "))
	})
	log.Fatal(http.Serve(listener, nil))
}
