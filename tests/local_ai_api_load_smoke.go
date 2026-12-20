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
func tokenizer() {
	const input = `{"model":"Qwen3-0.6B","content":"測試","context_window":10,"reserve_output":8}`
	invoke := func(args []string, data string) map[string]any {
		cmd := exec.Command("/agenticos", args...)
		cmd.Stdin = strings.NewReader(data)
		cmd.Stderr = os.Stderr
		b, e := cmd.Output()
		must(e)
		lines := strings.Split(strings.TrimSpace(string(b)), "\n")
		var got map[string]any
		must(json.Unmarshal([]byte(lines[len(lines)-1]), &got))
		return got
	}
	cli := invoke([]string{"--local-ai-tokens"}, input)
	check(cli["count"] == float64(3) && cli["tokens"] == nil && cli["context"].(map[string]any)["remaining"] == float64(-1), "CLI 純文字超額")
	result := invoke([]string{"--mcp", "--allow", "local_ai_tokens"}, `{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"local_ai_tokens","arguments":{"request":"{\"content\":\"測試\",\"offset\":1}"}}}
`)
	check(strings.Contains(fmt.Sprint(result), "tokens:[2 3]"), fmt.Sprint("MCP 分頁 ", result))
	const chat = `{"messages":[{"role":"user","content":"測試"}],"tools":[{"type":"function","function":{"name":"clock","parameters":{"type":"object"}}}],"context_window":"auto","reserve_output":4}`
	budget := invoke([]string{"--local-ai-tokens"}, chat)
	ctx := budget["context"].(map[string]any)
	check(ctx["window"] == float64(10) && ctx["remaining"] == float64(0) && ctx["fits"] == true && ctx["scope"] == "messages" && budget["count"] == float64(6), "對話預算")
	data, e := json.Marshal(chat)
	must(e)
	result = invoke([]string{"--mcp", "--allow", "local_ai_tokens"}, `{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"local_ai_tokens","arguments":{"request":`+string(data)+`}}}
`)
	mcp := result["result"].(map[string]any)["structuredContent"]
	check(fmt.Sprint(budget) == fmt.Sprint(mcp), "MCP 與 CLI 的對話預算不同")
	drain(call("POST", "tokenize", chat, engine, 401))
	drain(call("POST", "detokenize", chat, token, 400))
	body := drain(call("POST", "tokenize", chat, token, 200))
	check(!strings.Contains(body, "private") && !strings.Contains(body, "測試"), "不可輸出提示與引擎屬性")
	var api map[string]any
	must(json.Unmarshal([]byte(body), &api))
	check(fmt.Sprint(api["tokens"]) == "[1 2 3 4 5 6]", "對話分詞")
	delete(api, "tokens")
	check(fmt.Sprint(budget) == fmt.Sprint(api), "對外 API 與 CLI 的對話預算不同")
	for _, bad := range []string{
		`{"messages":[]}`, `{"messages":[{"role":"user","content":[{"type":"image_url"}]}]}`,
		`{"messages":[{"role":"assistant"}]}`, `{"content":"x","tools":[]}`,
		`{"messages":[{"role":"user","content":"x","url":"x"}]}`,
		strings.Replace(chat, "auto", "10", 1),
		strings.Replace(chat, "function", "remote", 1),
		strings.Replace(chat, "測試", strings.Repeat("x", 32768), 1),
		strings.Replace(chat, `"tools":`, `"tokens":[1],"tools":`, 1),
		strings.Replace(chat, `"tools":`, `"content":"x","tools":`, 1),
		strings.Replace(chat, `"tools":`, `"add_special":false,"tools":`, 1),
		strings.Replace(chat, `"tools":`, `"chat_template":"x","tools":`, 1),
	} {
		drain(call("POST", "tokenize", bad, token, 400))
	}
	for _, content := range []string{"malformed", "empty", "huge", "unsupported"} {
		body := drain(call("POST", "tokenize", strings.Replace(chat, "測試", content, 1), token, 502))
		check(!strings.Contains(body, "private"), "不可回傳模板錯誤內容")
	}
	fmt.Println("對話模板、工具規格、引擎視窗、CLI、MCP 與對外 API 一致，非法輸入與損壞模板均被拒絕")
	drain(call("POST", "tokenize", input, engine, 401))
	for _, bad := range []string{`{"content":"x","model":"other"}`, `{"content":"x","tokens":[2]}`, `{"tokens":[-2]}`, `{"content":"x","url":"http://example.org"}`, `{"content":"x","reserve_output":1}`, `{"content":"x","offset":3}`} {
		drain(call("POST", "tokenize", bad, token, 400))
	}
	drain(call("POST", "tokenize", strings.Repeat("a", 262145), token, 413))
	drain(call("POST", "detokenize", `{"tokens":[2147483648]}`, token, 400))
	drain(call("POST", "tokenize", `{"content":"bad"}`, token, 502))
	drain(call("POST", "tokenize", `{"content":"large"}`, token, 502))
	r := call("POST", "tokenize", input, token, 200)
	check(r.Header.Get("Cache-Control") == "no-store", "分詞不可快取")
	b := drain(r)
	check(strings.Contains(b, `"tokens":[1,2,3]`) && !strings.Contains(b, "private"), b)
	b = drain(call("POST", "detokenize", `{"tokens":[1,2,3]}`, token, 200))
	check(strings.Contains(b, `"content":"測試"`), b)
	fmt.Println("CLI、MCP、外部 API 分詞還原、預算、權限、容量及回覆過濾通過")
}

func main() {
	http.DefaultClient.Timeout = 10 * time.Second
	listener, e := net.Listen("tcp", "127.0.0.1:17865")
	must(e)
	finish := make(chan struct{})
	go http.Serve(listener, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		check(r.Header.Get("Authorization") == "Bearer "+engine, "內部金鑰")
		switch r.URL.Path {
		case "/props":
			check(r.Method == "GET", "讀取引擎視窗")
			fmt.Fprint(w, `{"default_generation_settings":{"n_ctx":10},"model_path":"private"}`)
		case "/apply-template":
			var obj map[string]any
			must(json.NewDecoder(r.Body).Decode(&obj))
			check(len(obj) == 2 && obj["tools"] != nil && r.Method == "POST", "模板只接受對話與函式")
			switch obj["messages"].([]any)[0].(map[string]any)["content"] {
			case "malformed":
				fmt.Fprint(w, `{"error":"private"}`)
			case "empty":
				fmt.Fprint(w, `{"prompt":""}`)
			case "huge":
				fmt.Fprint(w, `{"prompt":"`+strings.Repeat("x", 32769)+`"}`)
			case "unsupported":
				http.Error(w, "private", 404)
			case "測試":
				fmt.Fprint(w, `{"prompt":"private rendered","extra":"private"}`)
			default:
				panic("未驗證的內容不可送入模板")
			}
		case "/tokenize":
			var obj map[string]any
			must(json.NewDecoder(r.Body).Decode(&obj))
			if obj["content"] == "private rendered" {
				check(len(obj) == 3 && obj["add_special"] == true && obj["parse_special"] == true, "對話特殊符號")
				fmt.Fprint(w, `{"tokens":[1,2,3,4,5,6],"extra":"private"}`)
				return
			}
			check(len(obj) == 3 && obj["add_special"] == false && obj["parse_special"] == false, "引擎欄位")
			switch obj["content"] {
			case "bad":
				fmt.Fprint(w, `{"tokens":[-3]}`)
			case "large":
				fmt.Fprint(w, strings.Repeat(" ", 262145)+`{"tokens":[]}`)
			default:
				fmt.Fprint(w, `{"tokens":[1,2,3],"extra":"private"}`)
			}
		case "/detokenize":
			fmt.Fprint(w, `{"content":"測試"}`)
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
	tokenizer()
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
