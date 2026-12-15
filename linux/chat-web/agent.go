package main

import (
	"bytes"
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"os"
	"os/exec"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unicode"
)

const base = "/opt/agenticos/chat-web"
const desktopHome = "/var/lib/agenticos-dev/users/agenticos"
const pictures = desktopHome + "/Pictures/AgenticOS/"
const storeHome = "/var/lib/agenticos-dev/home"
const limit = 8 << 20

var runID = regexp.MustCompile("^[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}$")
var questionID = regexp.MustCompile("^[0-9]{1,20}$")
var id = regexp.MustCompile("^[a-zA-Z0-9_][a-zA-Z0-9_-]{0,22}$")
var pngName = regexp.MustCompile("^agenticos-[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}\\.png$")

type request struct {
	KeepFace, KeepPose                                                                          bool
	FaceBox                                                                                     []int
	Op, Token, User, Password, Thread, Mode, Text, File, IP, Effort, Question, Run, Size, Model string
	Confirm, Remember, Secure, NeedProfile                                                      bool
	Before, Cursor                                                                              int
	Data                                                                                        []byte
}
type response struct {
	Status int
	Body   []byte
	Token  string
}

func fail(code int, msg string) response {
	b, _ := json.Marshal(map[string]string{"error": msg})
	return response{Status: code, Body: b}
}
func ok() response  { return response{Status: 200, Body: []byte("{}")} }
func nonce() string { var b [32]byte; rand.Read(b[:]); return hex.EncodeToString(b[:]) }
func validLogin(q request) bool {
	if len(q.User) < 1 || len(q.User) > 100 || len(q.Password) < 1 || len(q.Password) > 1024 || strings.ContainsAny(q.User+q.Password, "\r\n\x00") {
		return false
	}
	c := exec.Command(base + "/verify")
	c.Env = []string{"PATH=/bin:/usr/bin"}
	c.Stdin = strings.NewReader(q.User + "\n" + q.Password + "\n")
	return c.Run() == nil
}
func asDesktop(c *exec.Cmd) {
	c.Env = []string{"HOME=" + desktopHome, "PATH=/opt/agenticos:/usr/local/bin:/usr/bin:/bin"}
	c.SysProcAttr = &syscall.SysProcAttr{Credential: &syscall.Credential{Uid: 1000, Gid: 1000}}
}
func cli(desktop bool, input string, args ...string) response {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	c := exec.CommandContext(ctx, "/opt/agenticos/agenticos", append(args, "--json")...)
	c.Env = []string{"HOME=" + storeHome, "PATH=/opt/agenticos:/usr/bin:/bin"}
	if desktop {
		asDesktop(c)
	}
	c.Stdin = strings.NewReader(input)
	var stderr bytes.Buffer
	c.Stderr = &stderr
	b, err := c.Output()
	if err != nil || !json.Valid(b) {
		if strings.Contains(stderr.String(), "找不到對話") {
			return fail(404, "找不到對話，請重新整理。")
		}
		if strings.Contains(stderr.String(), "其他工作") {
			return fail(409, "桌面正在處理其他工作，請稍後再試。")
		}
		return fail(503, "無法取得桌面回應。請確認已解鎖並設定 AI 供應商，再查閱對話紀錄。")
	}
	return response{Status: 200, Body: b}
}

const attachments = desktopHome + "/Downloads/AgenticOS/"

func attachmentName(name string) string {
	// 只保留檔名中的一般字元，避免把路徑、換行或指令傳給桌面。
	var out strings.Builder
	for _, r := range name {
		if out.Len() >= 96 {
			break
		}
		if unicode.IsLetter(r) || unicode.IsDigit(r) || strings.ContainsRune("._-", r) {
			out.WriteRune(r)
		} else {
			out.WriteByte('_')
		}
	}
	return strings.Trim(out.String(), ".")
}

// 圖片和附件均由桌面帳號讀寫，網頁不能指定目錄。
func imageIO(name string) error {
	if os.Getuid() != 1000 {
		return errors.New("uid")
	}
	if name == "upload" || strings.HasPrefix(name, "attach:") {
		b, e := io.ReadAll(io.LimitReader(os.Stdin, limit+1))
		if e != nil || len(b) == 0 || len(b) > limit {
			return errors.New("size")
		}
		ext := map[string]string{"image/png": ".png", "image/jpeg": ".jpg", "image/webp": ".webp"}[http.DetectContentType(b)]
		dir := pictures
		if filename, ok := strings.CutPrefix(name, "attach:"); ok {
			if filename == "" || filename != attachmentName(filename) {
				return errors.New("name")
			}
			dir = attachments
			ext = "-" + filename
		} else if ext == "" {
			return errors.New("format")
		}
		if e = os.MkdirAll(dir, 0700); e != nil {
			return e
		}
		path := dir + "web-" + nonce() + ext
		f, e := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
		if e != nil {
			return e
		}
		_, e = f.Write(b)
		closeErr := f.Close()
		if e != nil || closeErr != nil {
			os.Remove(path)
			return errors.New("write")
		}
		_, e = os.Stdout.WriteString(path)
		return e
	}
	name, small := strings.CutPrefix(name, "thumb:")
	if !pngName.MatchString(name) {
		return errors.New("name")
	}
	f, e := os.OpenFile(pictures+name, os.O_RDONLY|syscall.O_NOFOLLOW|syscall.O_NONBLOCK, 0)
	if e != nil {
		return e
	}
	defer f.Close()
	st, e := f.Stat()
	if e != nil || !st.Mode().IsRegular() || st.Size() > 32<<20 {
		return errors.New("size")
	}
	if small {
		return thumbnail(f, os.Stdout)
	}
	_, e = io.Copy(os.Stdout, io.LimitReader(f, 32<<20))
	return e
}
func runImage(name string, data []byte) ([]byte, error) {
	c := exec.Command(base+"/server", "image", name)
	asDesktop(c)
	c.Stdin = bytes.NewReader(data)
	return c.Output()
}

type chatChoice struct {
	ID      string   `json:"id"`
	Name    string   `json:"name"`
	Efforts []string `json:"efforts"`
}
type replyProfile struct {
	Models     []chatChoice `json:"models"`
	Images     []string     `json:"image_models"`
	ImageModel string       `json:"image_model"`
	Model      string       `json:"model"`
	Efforts    []string     `json:"efforts"`
}

// 與桌面生圖程序讀同一份啟用設定，舊設定可能沒有 model_name。
func imageModel(path string) string {
	f, err := os.Open(path)
	if err != nil {
		return ""
	}
	defer f.Close()
	var config struct {
		Name    string `json:"model_name"`
		Weights string `json:"diffusion_model"`
	}
	if json.NewDecoder(io.LimitReader(f, 65536)).Decode(&config) != nil {
		return ""
	}
	if config.Name == "" && config.Weights != "" {
		return "qwen-image-2.1-turbo"
	}
	return config.Name
}

const imageRoot = "/opt/agenticos/local-ai/image/"
const editName = "qwen-image-edit-2511-uncensored"

func installedImages(root string) []string {
	var names []string
	for _, slot := range []string{"image", "z-image", "qwen-edit", "chroma", "ernie", "current"} {
		dir := root + slot + "/"
		if _, err := os.Stat(dir + "ready"); err != nil {
			continue
		}
		name := imageModel(dir + "images.json")
		if !slices.Contains([]string{"qwen-image-2.1-turbo", "z-image-turbo", editName, "uncanny-chroma-v1.3-flash", "ernie-image-turbo-unfiltered-q8"}, name) || slices.Contains(names, name) {
			continue
		}
		var cfg struct {
			Diffusion             string `json:"diffusion_model"`
			LLM, VAE, Vision, Exe string
		}
		b, err := os.ReadFile(dir + "images.json")
		if err != nil || json.Unmarshal(b, &cfg) != nil {
			continue
		}
		files := []string{cfg.Diffusion, cfg.LLM, cfg.VAE, cfg.Exe}
		if name == editName {
			files = append(files, cfg.Vision)
		}
		ready := true
		for _, f := range files {
			if st, e := os.Stat(f); e != nil || !st.Mode().IsRegular() || st.Size() == 0 {
				ready = false
				break
			}
		}
		if ready {
			names = append(names, name)
		}
	}
	return names
}

func currentProfile() replyProfile {
	var p replyProfile
	r := cli(false, "", "--reply-profile")
	if r.Status != 200 || json.Unmarshal(r.Body, &p) != nil {
		p = replyProfile{}
	}
	p.Images = installedImages(imageRoot)
	if active := imageModel(imageRoot + "current/images.json"); slices.Contains(p.Images, active) {
		p.ImageModel = active
	}
	return p
}

func attachProgress(live map[string]any, data []byte) {
	var event struct {
		Phase    string
		Summary  string
		Reasoned bool
	}
	if len(data) > 65536 || json.Unmarshal(data, &event) != nil {
		return
	}
	if event.Phase == "thinking" || event.Phase == "answering" {
		live["phase"] = event.Phase
	}
	if event.Reasoned {
		live["reasoned"] = true
	}
	if len(event.Summary) <= 8192 {
		live["summary"] = event.Summary
	}
}

func preserveOptions(q request) (string, bool) {
	if !q.KeepFace && !q.KeepPose && q.FaceBox == nil {
		return "", true
	}
	if q.Mode != "edit" {
		return "", false
	}
	kind := "face"
	if q.KeepFace && q.KeepPose {
		kind = "both"
	} else if q.KeepPose {
		kind = "pose"
	}
	opts := "--preserve " + kind + " "
	if box := q.FaceBox; box != nil {
		if !q.KeepFace || len(q.Data) == 0 || len(box) != 4 || q.Size == "" {
			return "", false
		}
		coords := make([]string, 4)
		for i, n := range box {
			if n < 0 || n > 10000 {
				return "", false
			}
			coords[i] = strconv.Itoa(n)
		}
		if box[2]-box[0] < 100 || box[3]-box[1] < 100 {
			return "", false
		}
		opts += "--face-box " + strings.Join(coords, ",") + " "
	}
	return opts, true
}

func sizeOption(size string) (string, bool) {
	switch size {
	case "":
		return "", true
	case "512x512", "576x432", "624x416", "768x432", "432x576", "416x624", "432x768", "1024x1024", "1152x864", "1248x832", "1280x720", "864x1152", "832x1248", "720x1280":
		return "--size " + size + " ", true
	}
	return "", false
}
func agent(q request) response {
	if _, e := os.Stat("/etc/agenticos/screen-locked"); !os.IsNotExist(e) {
		return fail(423, "請先在設備上解鎖桌面。")
	}
	invalid := fail(400, "請檢查輸入內容。")
	switch q.Op {
	case "rename", "delete":
		if !id.MatchString(q.Thread) {
			return invalid
		}
		if q.Op == "delete" {
			if !q.Confirm {
				return invalid
			}
			return cli(true, "", "--conversation-edit", "delete", q.Thread, "--confirm")
		}
		title := strings.TrimSpace(q.Text)
		if title == "" || len(title) > 128 || strings.IndexFunc(title, unicode.IsControl) >= 0 {
			return fail(400, "名稱不得空白、換行或超過 128 位元組。")
		}
		return cli(true, title, "--conversation-edit", "rename", q.Thread, "--stdin")
	case "list":
		args := []string{"--conversation-search", ""}
		if q.Cursor > 0 {
			args = append(args, "--cursor", strconv.Itoa(q.Cursor))
		}
		return cli(false, "", args...)
	case "live", "answer":
		if q.Op == "answer" && (!id.MatchString(q.Thread) || !runID.MatchString(q.Run) || !questionID.MatchString(q.Question) || strings.TrimSpace(q.Text) == "" || len(q.Text) > 2048 || strings.ContainsRune(q.Text, 0)) {
			return invalid
		}
		r := cli(true, "", "--reply-live")
		var live map[string]any
		if r.Status != 200 || json.Unmarshal(r.Body, &live) != nil {
			return r
		}
		run, _ := live["run_id"].(string)
		same := live["state"] == "running" && live["thread_id"] == q.Thread && id.MatchString(q.Thread) && runID.MatchString(run)
		if !same {
			if q.Op == "answer" {
				return fail(409, "提問已結束，請重新整理。")
			}
			if live["state"] != "idle" {
				live = map[string]any{"state": "busy"}
			}
			if live["state"] == "idle" || q.NeedProfile {
				live["profile"] = currentProfile()
			}
			r.Body, _ = json.Marshal(live)
			return r
		}
		if live["waiting_for"] != nil {
			pending := cli(true, "", "--reply-question")
			var question map[string]any
			if pending.Status == 200 && json.Unmarshal(pending.Body, &question) == nil && question["state"] == "waiting" {
				if q.Op == "answer" && q.Run == run && question["id"] == q.Question {
					return cli(true, q.Text, "--reply-question", q.Question, "--stdin")
				}
				live["question"] = question
			}
		}
		if q.Op == "answer" {
			return fail(409, "提問已結束，請重新整理。")
		}
		if q.NeedProfile {
			live["profile"] = currentProfile()
		}
		if data, err := os.ReadFile("/run/agenticos-progress-" + run); err == nil {
			attachProgress(live, data)
		}
		r.Body, _ = json.Marshal(live)
		return r
	case "history":
		if !id.MatchString(q.Thread) {
			return invalid
		}
		args := []string{"--conversation-history", q.Thread}
		if q.Before > 0 {
			args = append(args, "--before", strconv.Itoa(q.Before))
		}
		return cli(false, "", args...)
	case "image", "thumbnail":
		if !pngName.MatchString(q.File) {
			return invalid
		}
		if q.Op == "thumbnail" {
			q.File = "thumb:" + q.File
		}
		b, e := runImage(q.File, nil)
		if e != nil || http.DetectContentType(b) != "image/png" {
			return fail(404, "圖片不存在")
		}
		return response{Status: 200, Body: b}
	case "send":
		dest := q.Thread
		if dest == "" {
			dest = "--new"
		} else if !id.MatchString(dest) {
			return invalid
		}
		text := strings.TrimSpace(q.Text)
		if text == "" || strings.ContainsRune(text, 0) {
			return invalid
		}
		if len(text) > 2048 {
			return fail(400, "訊息超過 2048 位元組。")
		}
		args := []string{"--reply-send", dest, "--stdin"}
		var change string
		var profile replyProfile
		unavailable := fail(409, "所選模型無法使用，請重新整理。")
		if q.Mode == "chat" && (q.Model != "" || q.Effort != "" && q.Effort != "auto") {
			profile = currentProfile()
			if q.Model != "" && q.Model != profile.Model {
				for _, m := range profile.Models {
					if m.Name == q.Model {
						change = m.ID
						profile.Efforts = m.Efforts
						break
					}
				}
				if change == "" {
					return unavailable
				}
			}
		}
		if q.Effort != "" && q.Effort != "auto" {
			if q.Mode != "chat" {
				return invalid
			}
			switch q.Effort {
			case "none", "on", "low", "medium", "high", "xhigh":
				if !slices.Contains(profile.Efforts, q.Effort) {
					return fail(409, "目前模型不支援此強度，請重新選擇。")
				}
				args = append(args, "--effort", q.Effort)
			default:
				return invalid
			}
		}
		size, valid := sizeOption(q.Size)
		if !valid || (q.Mode == "chat" && size != "") {
			return invalid
		}
		if q.Mode != "chat" && q.Model != "" {
			if !slices.Contains(installedImages(imageRoot), q.Model) {
				return unavailable
			}
			if q.Model == editName && q.Mode != "edit" {
				return invalid
			}
			size = "--model " + q.Model + " " + size
		}
		keep, ok := preserveOptions(q)
		if !ok {
			return invalid
		}
		size += keep
		switch q.Mode {
		case "chat":
			if len(q.Data) > 0 || q.File != "" {
				filename := attachmentName(q.File)
				if len(q.Data) == 0 || len(q.Data) > limit || filename == "" {
					return invalid
				}
				// 先檢查完整訊息長度，避免拒收後遺留附件。
				const prefix = "\n\n[附件] "
				if len(text)+len(prefix)+len(attachments)+len("web-")+64+1+len(filename) > 2048 {
					return fail(400, "含指令的訊息超過 2048 位元組。")
				}
				path, e := runImage("attach:"+filename, q.Data)
				if e != nil {
					return fail(400, "無法儲存附件。")
				}
				text += prefix + string(path)
			}
		case "generate":
			if len(q.Data) > 0 || q.File != "" {
				return invalid
			}
			text = "/generate " + size + text
		case "edit":
			if len(q.Data) > 0 {
				// 在寫入原圖之前預留完整路徑和編輯選項的空間。
				const overhead = len(`/edit-image "" `) + len(pictures) + len("web-") + 64 + len(".webp")
				if len(text)+len(size)+overhead > 2048 {
					return fail(400, "含指令的訊息超過 2048 位元組。")
				}
				if len(text) > 1800 || len(q.Data) > limit {
					return invalid
				}
				path, e := runImage("upload", q.Data)
				if e != nil {
					return fail(400, "請選擇 8 MiB 以內的 PNG、JPEG 或 WebP。")
				}
				text = "/edit-image \"" + string(path) + "\" " + size + text
			} else {
				if dest == "--new" {
					return fail(400, "請選擇原圖，或先在這個對話生圖。")
				}
				text = "/edit-image @1 " + size + text
			}
		default:
			return invalid
		}
		if len(text) > 2048 {
			return fail(400, "含指令的訊息超過 2048 位元組。")
		}
		if change != "" {
			live := cli(true, "", "--reply-live")
			var state struct{ State string }
			if live.Status != 200 || json.Unmarshal(live.Body, &state) != nil || state.State != "idle" {
				return fail(409, "桌面正在處理其他工作，請稍後再試。")
			}
			// 僅由站台目錄取得識別碼。切換時沿用桌面服務的鎖定、健康檢查與失敗還原。
			cmd := exec.Command("/usr/local/libexec/agenticos-local-ai", "installed", "--existing", change)
			if cmd.Run() != nil || currentProfile().Model != q.Model {
				return unavailable
			}
		}
		return cli(true, text, args...)
	}
	return invalid
}
