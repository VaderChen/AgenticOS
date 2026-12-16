// 在隔離 Linux 容器中，以假模型服務驗證真實對外 API，不使用實機金鑰。
package main

import (
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"strings"
	"time"
)

func check(ok bool, what string) {
	if !ok {
		panic(what)
	}
}
func must(e error) {
	if e != nil {
		panic(e)
	}
}

var token = strings.Repeat("a", 64)
var engine = strings.Repeat("b", 64)

func call(method, path, body, key string, code int) *http.Response {
	req, e := http.NewRequest(method, "http://127.0.0.1:17866/v1/"+path, strings.NewReader(body))
	must(e)
	if key != "" {
		req.Header.Set("Authorization", "Bearer "+key)
	}
	r, e := http.DefaultClient.Do(req)
	must(e)
	check(r.StatusCode == code, fmt.Sprint(path, " HTTP ", r.StatusCode))
	return r
}
func drain(r *http.Response) string {
	defer r.Body.Close()
	b, e := io.ReadAll(r.Body)
	must(e)
	return string(b)
}
func metrics() map[string]any {
	r := call("GET", "metrics", "", token, 200)
	check(r.Header.Get("Cache-Control") == "no-store", "統計不可快取")
	b := drain(r)
	check(!strings.Contains(b, "private") && !strings.Contains(b, token), "不應回傳內容或金鑰")
	var m map[string]any
	must(json.Unmarshal([]byte(b), &m))
	return m
}
func local() map[string]any {
	out, e := exec.Command("/agenticos", "--local-ai-status", "--json").Output()
	must(e)
	var m map[string]any
	must(json.Unmarshal(out, &m))
	return m
}
func main() {
	http.DefaultClient.Timeout = 10 * time.Second
	listener, e := net.Listen("tcp", "127.0.0.1:17865")
	must(e)
	finish := make(chan struct{})
	go http.Serve(listener, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		check(r.Header.Get("Authorization") == "Bearer "+engine, "內部金鑰")
		switch r.URL.Path {
		case "/v1/chat/completions":
			w.Header().Set("Content-Type", "text/event-stream")
			fmt.Fprint(w, "data: private\n\n")
			w.(http.Flusher).Flush()
			select {
			case <-finish:
				fmt.Fprint(w, "data: [DONE]\n\n")
			case <-r.Context().Done():
			}
		case "/v1/completions":
			http.Error(w, "failure", 502)
		case "/v1/responses":
			w.Header().Set("Content-Type", "text/event-stream")
			for i := 0; i < 100; i++ {
				if _, e := fmt.Fprintln(w, strings.Repeat("x", 8192)); e != nil {
					return
				}
				w.(http.Flusher).Flush()
				time.Sleep(10 * time.Millisecond)
			}
		case "/v1/models":
			fmt.Fprint(w, "{}")
		default:
			panic(r.URL.Path)
		}
	}))
	proc := exec.Command("/agenticos", "--local-ai-api", "serve")
	proc.Stderr = os.Stderr
	must(proc.Start())
	defer proc.Process.Kill()
	for i := 0; i < 100; i++ {
		c, e := net.DialTimeout("tcp", "127.0.0.1:17866", time.Second)
		if e == nil {
			c.Close()
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	drain(call("GET", "metrics", "", "", 200))
	for _, host := range []string{"localhost:17866", "example.org:17866", "127.0.0.1:17866"} {
		req, err := http.NewRequest("GET", "http://127.0.0.1:17866/v1/models", nil)
		must(err)
		req.Host = host
		want := 401
		if host == "localhost:17866" {
			want = 200
		} else if host == "127.0.0.1:17866" {
			req.Header.Set("X-Forwarded-For", "127.0.0.1")
		}
		resp, err := http.DefaultClient.Do(req)
		must(err)
		drain(resp)
		check(resp.StatusCode == want, "本機來源與轉送驗證")
	}
	drain(call("GET", "metrics", "", engine, 401))
	drain(call("GET", "models", "", token, 200))
	check(metrics()["busy"] == false, "初始閒置")
	r := call("POST", "chat/completions", "{}", token, 200)
	check(metrics()["busy"] == true, "串流尚未結束")
	drain(call("POST", "responses", "{}", token, 429))
	check(local()["external_api"].(map[string]any)["busy_rejections"] == float64(1), "CLI 忙碌計數")
	close(finish)
	check(strings.Contains(drain(r), "[DONE]"), "串流完成")
	m := metrics()
	check(m["busy"] == false && m["completed"] == float64(1) && m["last_http_status"] == float64(200), "完成計數")
	drain(call("POST", "chat/completions", "{", token, 400))
	drain(call("POST", "completions", "{}", token, 502))
	m = metrics()
	check(m["failed"] == float64(2) && m["last_http_status"] == float64(502), "失敗計數")
	r = call("POST", "responses", "{}", token, 200)
	r.Body.Close()
	for i := 0; i < 100; i++ {
		m = metrics()
		if m["busy"] == false {
			break
		}
		time.Sleep(time.Millisecond * 25)
	}
	check(m["cancelled"] == float64(1) && m["busy"] == false, fmt.Sprint(m))
	cmd := exec.Command("/agenticos", "--mcp", "--allow", "local_ai_api_load")
	cmd.Stdin = strings.NewReader(`{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"local_ai_api_load","arguments":{}}}
`)
	out, e := cmd.Output()
	must(e)
	check(strings.Contains(string(out), "busy_rejections") && !strings.Contains(string(out), "isError\":true"), string(out))
	must(proc.Process.Kill())
	proc.Wait()
	check(local()["external_api"] == nil, "忽略舊程序")
	fmt.Println("模型 API、CLI、MCP 通過", m)
}
