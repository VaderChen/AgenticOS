//go:build linux

// 由本機推論服務啟動。文字沿用原有驗證，圖片只接受桌面帳號的本機請求。
package main

import (
	"agenticos/chat-web/internal/localaccess"

	"bytes"
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"net/http/httputil"
	"os"
	"os/exec"
	"os/signal"
	"os/user"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"time"
)

const runtimeDir = "/run/agenticos-local-ai"
const config = "/opt/agenticos/local-ai/image/current/images.json"
const launcher = "/usr/local/libexec/agenticos-local-ai-server"

type engine struct {
	key    string
	name   string
	cmd    *exec.Cmd
	done   chan struct{}
	socket string
	peak   int
}

func (e *engine) alive() bool {
	if e.cmd == nil {
		return false
	}
	select {
	case <-e.done:
		return false
	default:
		return true
	}
}
func (e *engine) close() {
	if e.alive() {
		e.cmd.Process.Signal(syscall.SIGTERM)
		select {
		case <-e.done:
		case <-time.After(3 * time.Second):
			e.cmd.Process.Kill()
			<-e.done
		}
	}
	e.cmd = nil
	os.Remove(e.socket)
}
func (e *engine) transport() *http.Transport {
	return &http.Transport{DisableKeepAlives: true, DialContext: func(ctx context.Context, _, _ string) (net.Conn, error) {
		return (&net.Dialer{}).DialContext(ctx, "unix", e.socket)
	}}
}
func (e *engine) start(ctx context.Context, key string, args []string) error {
	e.close()
	cmd := exec.Command(args[0], args[1:]...)
	cmd.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGKILL}
	cmd.Stderr = os.Stderr
	if err := cmd.Start(); err != nil {
		return err
	}
	done := make(chan struct{})
	e.cmd, e.done, e.key = cmd, done, key
	go func() { cmd.Wait(); close(done) }()
	ctx, cancel := context.WithTimeout(ctx, 120*time.Second)
	defer cancel()
	for e.alive() {
		c, err := net.DialTimeout("unix", e.socket, time.Second)
		if err == nil {
			c.Close()
			return nil
		}
		select {
		case <-ctx.Done():
			e.close()
			return ctx.Err()
		case <-time.After(100 * time.Millisecond):
		}
	}
	return errors.New("模型程序已離開")
}

type pool struct {
	gate                        chan struct{}
	text, image                 engine
	model, device, token, alias string
	args                        []string
}

func (p *pool) enter(w http.ResponseWriter, r *http.Request) bool {
	select {
	case p.gate <- struct{}{}:
		return true
	case <-r.Context().Done():
		return false
	case <-time.After(120 * time.Second):
		http.Error(w, "模型忙碌中", 503)
		return false
	}
}
func sampleMemory(ctx context.Context) gpuMemory {
	ctx, cancel := context.WithTimeout(ctx, 2*time.Second)
	defer cancel()
	b, err := exec.CommandContext(ctx, "nvidia-smi", "--query-gpu=index,uuid,memory.free,memory.total", "--format=csv,noheader,nounits").Output()
	if err != nil {
		return unknownMemory
	}
	visible, specified := os.LookupEnv("CUDA_VISIBLE_DEVICES")
	return selectedMemory(string(b), visible, specified)
}

// 相同模型直接重用。只有已知顯存不足時才釋放另一個閒置引擎。
func evict(same bool, free, need int) bool { return !same && free >= 0 && free < need }

var errImageCapacity = errors.New("顯存不足，暫時無法使用主記憶體承接權重")

// 相同模型不取樣。換圖前先檢查單卡上限，避免明知無法啟動仍卸載常駐引擎。
// 文字引擎允許分層載入，只有圖片引擎傳入完整權重大小。
func prepare(ctx context.Context, e, other *engine, key string, need, imageWeights int) (bool, int, error) {
	if err := ctx.Err(); err != nil {
		return false, -1, err
	}
	if e.alive() && e.key == key {
		return true, 0, nil
	}
	replacing := e.alive()
	var memory gpuMemory
	if !replacing || imageWeights > 0 {
		memory = sampleMemory(ctx)
		if imageWeights > 0 && memory.total > 0 && memory.total < need && (replacing || other.alive()) {
			if !currentBudget(ctx).canOffload(imageWeights) {
				return false, memory.free, errImageCapacity
			}
		}
	}
	if err := ctx.Err(); err != nil {
		return false, -1, err
	}
	if replacing {
		e.close()
		memory = sampleMemory(ctx)
	}
	if ctx.Err() == nil && other.alive() && evict(false, memory.free, need) {
		other.close()
		memory = sampleMemory(ctx)
	}
	return false, memory.free, ctx.Err()
}
func (p *pool) chat(w http.ResponseWriter, r *http.Request) {
	if r.URL.Path == "/health" && r.Method == "GET" {
		w.Header().Set("Content-Type", "application/json")
		io.WriteString(w, `{"status":"ok"}`)
		return
	}
	auth := r.Header.Get("Authorization")
	key := r.Header.Get("X-API-Key")
	direct := auth == "" && key == "" && localaccess.Direct(r, "http", "17865")
	if !direct && subtle.ConstantTimeCompare([]byte(auth), []byte("Bearer "+p.token)) != 1 && subtle.ConstantTimeCompare([]byte(key), []byte(p.token)) != 1 {
		http.Error(w, "需要本機推論授權", 401)
		return
	}
	if r.URL.Path == "/pool" || strings.HasPrefix(r.URL.Path, "/pool/") {
		http.NotFound(w, r)
		return
	}
	if r.Method == "GET" && (r.URL.Path == "/v1/models" || r.URL.Path == "/models") {
		w.Header().Set("Content-Type", "application/json")
		item := map[string]any{"id": p.alias, "name": p.alias, "object": "model", "owned_by": "local"}
		json.NewEncoder(w).Encode(map[string]any{"object": "list", "data": []any{item}, "models": []any{item}})
		return
	}
	if !p.enter(w, r) {
		return
	}
	defer func() { <-p.gate }()
	e := &p.text
	warm, free, err := prepare(r.Context(), e, &p.image, p.model, e.peak+512, 0)
	if err != nil {
		return
	}
	if !warm {
		if err := e.start(r.Context(), p.model, currentBudget(r.Context()).textArgs(p.args)); err != nil {
			http.Error(w, "文字模型啟動失敗", 503)
			return
		}
		// 文字引擎會先建立 socket 再讀取權重，避免第一輪請求遇到載入中的 503。
		ready := false
		client := http.Client{Transport: e.transport(), Timeout: time.Second}
		for deadline := time.Now().Add(120 * time.Second); time.Now().Before(deadline) && e.alive() && r.Context().Err() == nil; {
			resp, err := client.Get("http://localhost/health")
			if err == nil {
				resp.Body.Close()
				if resp.StatusCode == 200 {
					ready = true
					break
				}
			}
			time.Sleep(150 * time.Millisecond)
		}
		if !ready {
			e.close()
			http.Error(w, "模型尚未就緒", 503)
			return
		}
		e.name = p.model
		exec.Command(launcher, "--register-runtime", strconv.Itoa(e.cmd.Process.Pid), "cuda", p.device, p.model).Run()
	}
	proxy := httputil.ReverseProxy{Transport: e.transport(), Rewrite: func(q *httputil.ProxyRequest) { q.Out.URL.Scheme = "http"; q.Out.URL.Host = "localhost" }, FlushInterval: -1}
	proxy.ServeHTTP(w, r)
	if !warm && free > 0 {
		if after := sampleMemory(r.Context()).free; after >= 0 {
			if after < free {
				e.peak = free - after
			}
		}
	}
}

type profile struct {
	Exe, LLM, VAE, Sigmas, Vision string
	Model                         string `json:"model_name"`
	Diffusion                     string `json:"diffusion_model"`
	Args                          []string
}
type job struct {
	Slot                string
	Prompt              string
	Width, Height, Seed int
	Source              string
	Strength            float64
	Key                 string
}

func (p *pool) render(w http.ResponseWriter, r *http.Request) {
	var j job
	if r.Method != "POST" || r.URL.Path != "/render" || json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<20)).Decode(&j) != nil || j.Width < 64 || j.Height < 64 || j.Width > 1280 || j.Height > 1280 || j.Width*j.Height > 1024*1024 || len(j.Prompt) > 65536 || strings.Contains(j.Prompt, "<") {
		http.Error(w, "圖片參數不適用", 400)
		return
	}
	if !p.enter(w, r) {
		return
	}
	defer func() { <-p.gate }()
	path := config
	switch j.Slot {
	case "":
	case "image", "z-image", "qwen-edit", "chroma", "ernie":
		path = filepath.Join(filepath.Dir(filepath.Dir(config)), j.Slot, "images.json")
	default:
		http.Error(w, "圖片模型不存在", 400)
		return
	}
	data, err := os.ReadFile(path)
	var cfg profile
	if err != nil || json.Unmarshal(data, &cfg) != nil || fmt.Sprintf("%x", sha256.Sum256(data)) != j.Key || len(cfg.Args) < 2 || cfg.Args[0] != "--backend" || !strings.EqualFold(cfg.Args[1], p.device) {
		http.Error(w, "生圖設定已變動", 409)
		return
	}
	var weightBytes uint64
	edit := cfg.Model == "qwen-image-edit-2511-uncensored"
	steps := 8
	weights := []string{cfg.Diffusion, cfg.LLM, cfg.VAE}
	if edit {
		if j.Source == "" || cfg.Vision == "" {
			http.Error(w, "需要原圖與視覺編碼器", 400)
			return
		}
		steps = 4
		weights = append(weights, cfg.Vision)
	}
	for _, path := range weights {
		info, err := os.Stat(path)
		if err != nil {
			http.Error(w, "找不到權重", 503)
			return
		}
		if !info.Mode().IsRegular() || info.Size() <= 0 || uint64(info.Size()) > ^uint64(0)-weightBytes {
			http.Error(w, "模型權重大小無效", 503)
			return
		}
		weightBytes += uint64(info.Size())
	}
	e := &p.image
	// 先加總主模型、編碼器及 VAE，再統一進位，與逐次啟動的引擎一致。
	weightMiB := int((weightBytes-1)/(1<<20) + 1)
	warm, free, err := prepare(r.Context(), e, &p.text, j.Key, weightMiB+imageWorkspaceMiB, weightMiB)
	if err != nil {
		if errors.Is(err, errImageCapacity) {
			http.Error(w, err.Error(), http.StatusInsufficientStorage)
		}
		return
	}
	if !warm {
		encoder := "--llm"
		if cfg.Model == "uncanny-chroma-v1.3-flash" {
			encoder = "--t5xxl"
		}
		args := []string{cfg.Exe, "--private-server", "--listen-ip", e.socket, "--diffusion-model", cfg.Diffusion, encoder, cfg.LLM, "--vae", cfg.VAE, "--steps", strconv.Itoa(steps), "--cfg-scale", "1.0", "--sampling-method", "euler"}
		if edit {
			args = append(args, "--llm_vision", cfg.Vision, "--flow-shift", "3")
		} else if cfg.Model != "z-image-turbo" && cfg.Model != "uncanny-chroma-v1.3-flash" && cfg.Model != "ernie-image-turbo-unfiltered-q8" {
			if cfg.Sigmas == "" {
				cfg.Sigmas = "1.0,0.978453,0.95418,0.926626,0.89508,0.845148,0.704534,0.414568,0.0"
			}
			args = append(args, "--sigmas", cfg.Sigmas)
		}
		args = append(args, cfg.Args...)
		args, ok := currentBudget(r.Context()).imageArgs(args, free, weightMiB)
		if !ok {
			http.Error(w, errImageCapacity.Error(), http.StatusInsufficientStorage)
			return
		}
		if err := e.start(r.Context(), j.Key, args); err != nil {
			http.Error(w, "圖片模型啟動失敗", 503)
			return
		}
		e.name = cfg.Model
		if e.name == "" {
			e.name = "qwen-image-2.1-turbo"
		}
	}
	payload := map[string]any{"prompt": j.Prompt, "width": j.Width, "height": j.Height, "seed": j.Seed, "steps": steps, "batch_size": 1, "cfg_scale": 1, "sampler_name": "Euler"}
	endpoint := "txt2img"
	if edit {
		payload["extra_images"] = []string{j.Source}
	} else if j.Source != "" {
		endpoint = "img2img"
		payload["init_images"] = []string{j.Source}
		payload["denoising_strength"] = j.Strength
	}
	body, _ := json.Marshal(payload)
	req, _ := http.NewRequestWithContext(r.Context(), "POST", "http://localhost/sdapi/v1/"+endpoint, bytes.NewReader(body))
	req.Header.Set("Content-Type", "application/json")
	resp, err := e.transport().RoundTrip(req)
	if err != nil {
		e.close()
		http.Error(w, "圖片引擎未回應", 502)
		return
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		e.close()
		http.Error(w, "圖片引擎不支援此請求", 502)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("X-Model-Reused", strconv.FormatBool(warm))
	if _, err = io.Copy(w, io.LimitReader(resp.Body, 32<<20)); err != nil {
		e.close()
	}
}

func main() {
	if len(os.Args) < 5 || os.Geteuid() == 0 {
		log.Fatal("推論服務參數或帳號錯誤")
	}
	desktop, err := user.Lookup("agenticos")
	if err != nil {
		log.Fatal(err)
	}
	dir, err := os.MkdirTemp(runtimeDir, "pool-")
	if err != nil {
		log.Fatal(err)
	}
	defer os.RemoveAll(dir)
	p := pool{gate: make(chan struct{}, 1), model: os.Args[1], device: os.Args[2]}
	p.text.socket = filepath.Join(dir, "llama.sock")
	p.image.socket = filepath.Join(dir, "sd.sock")
	defer p.text.close()
	defer p.image.close()
	for args := os.Args[3:]; len(args) > 0; args = args[1:] {
		if len(args) > 1 && args[0] == "--sleep-idle-seconds" {
			args = args[1:]
			continue
		}
		if len(args) > 1 && args[0] == "--host" {
			p.args = append(p.args, "--host", p.text.socket)
			args = args[1:]
			continue
		}
		if len(args) > 1 && args[0] == "--alias" {
			p.alias = args[1]
		}
		if len(args) > 1 && args[0] == "--model" {
			if fi, err := os.Stat(args[1]); err == nil {
				p.text.peak = int(fi.Size()>>20) + 1024
			}
		}
		p.args = append(p.args, args[0])
	}
	token, err := os.ReadFile("/var/lib/agenticos-local-ai/api-key")
	if err != nil || len(bytes.TrimSpace(token)) == 0 {
		log.Fatal("缺少推論授權")
	}
	p.token = string(bytes.TrimSpace(token))
	tcp, err := net.Listen("tcp", "127.0.0.1:17865")
	if err != nil {
		log.Fatal(err)
	}
	path := runtimeDir + "/render.sock"
	os.Remove(path)
	sock, err := net.ListenUnix("unix", &net.UnixAddr{Name: path, Net: "unix"})
	if err != nil {
		log.Fatal(err)
	}
	if err = os.Chmod(path, 0666); err != nil {
		log.Fatal(err)
	}
	server := &http.Server{Handler: http.HandlerFunc(p.local), ReadTimeout: 20 * time.Second, ConnContext: func(ctx context.Context, c net.Conn) context.Context {
		allowed := false
		if raw, err := c.(*net.UnixConn).SyscallConn(); err == nil {
			raw.Control(func(fd uintptr) {
				cred, err := syscall.GetsockoptUcred(int(fd), syscall.SOL_SOCKET, syscall.SO_PEERCRED)
				if err == nil {
					allowed = strconv.Itoa(int(cred.Uid)) == desktop.Uid
				}
			})
		}
		if !allowed {
			c.Close()
		}
		return ctx
	}}
	go server.Serve(sock)
	chat := &http.Server{Handler: http.HandlerFunc(p.chat), ReadHeaderTimeout: 10 * time.Second}
	stop := make(chan os.Signal, 1)
	signal.Notify(stop, syscall.SIGTERM, syscall.SIGINT)
	go func() { <-stop; server.Close(); chat.Close() }()
	if err := chat.Serve(tcp); err != http.ErrServerClosed {
		log.Print(err)
	}
	p.gate <- struct{}{}
}
