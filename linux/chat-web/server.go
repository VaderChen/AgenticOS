package main

import (
	"agenticos/chat-web/internal/localaccess"

	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	_ "embed"
	"encoding/binary"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"log"
	"math/big"
	"net"
	"net/http"
	"os"
	"os/exec"
	"strings"
	"sync"
	"syscall"
	"time"
)

//go:embed index.html
var html []byte

//go:embed vendor-js/marked.js
var marked []byte

//go:embed i18n.js
var languages []byte

//go:embed mark.svg
var logo []byte

//go:embed messages.js
var messageComponents []byte

//go:embed app.js
var js []byte

//go:embed style.css
var css []byte

type loginSession struct {
	expires     time.Time
	preferences string
}

func (s loginSession) info() response {
	r := ok()
	r.Body, _ = json.Marshal(map[string]string{"preferences": s.preferences})
	return r
}

type broker struct {
	sessions map[string]loginSession
	attempts map[string][]time.Time
	verify   func(request) bool
	run      func(request) response
}

func (q request) lifetime() time.Duration {
	if q.Remember && q.Secure {
		return 7 * 24 * time.Hour
	}
	if q.Remember {
		return 8 * time.Hour
	}
	return 30 * time.Minute
}

func (b *broker) handle(q request) response {
	now := time.Now()
	for k, v := range b.sessions {
		if !v.expires.After(now) {
			delete(b.sessions, k)
		}
	}
	if q.Op == "login" {
		for k, ts := range b.attempts {
			for len(ts) > 0 && now.Sub(ts[0]) > time.Minute {
				ts = ts[1:]
			}
			if len(ts) == 0 {
				delete(b.attempts, k)
			} else {
				b.attempts[k] = ts
			}
		}
		if len(b.attempts[q.IP]) >= 5 || len(b.attempts) >= 128 || len(b.sessions) >= 32 {
			return fail(429, "登入次數過多，請稍後再試。")
		}
		if !b.verify(q) {
			b.attempts[q.IP] = append(b.attempts[q.IP], now)
			return fail(401, "帳號或密碼不正確。")
		}
		delete(b.attempts, q.IP)
		delete(b.sessions, q.Token)
		token := nonce()
		b.sessions[token] = loginSession{now.Add(q.lifetime()), fmt.Sprintf("%x", sha256.Sum256([]byte(q.User)))}
		r := b.sessions[token].info()
		r.Token = token
		return r
	}
	// 網路程序會以連線資訊覆寫 JSON 的 IP，本機不簽發可攜出站台的登入憑證。
	if localaccess.Loopback(q.IP) && q.Token == "" {
		switch q.Op {
		case "resume":
			return loginSession{preferences: "local"}.info()
		case "logout":
			return ok()
		}
		return b.run(q)
	}
	if _, ok := b.sessions[q.Token]; !ok {
		return fail(401, "請重新登入。")
	}
	if q.Op == "resume" {
		return b.sessions[q.Token].info()
	}
	if q.Op == "logout" {
		delete(b.sessions, q.Token)
		return ok()
	}
	return b.run(q)
}

// 私有管道使用有上限的訊框，網路程序無法要求任意命令。
func send(w io.Writer, v any) error {
	p, e := json.Marshal(v)
	if e != nil {
		return e
	}
	if e = binary.Write(w, binary.BigEndian, uint32(len(p))); e != nil {
		return e
	}
	_, e = w.Write(p)
	return e
}
func receive(r io.Reader, v any, max uint32) error {
	var size uint32
	if e := binary.Read(r, binary.BigEndian, &size); e != nil {
		return e
	}
	if size > max {
		return errors.New("frame too large")
	}
	p := make([]byte, size)
	if _, e := io.ReadFull(r, p); e != nil {
		return e
	}
	return json.Unmarshal(p, v)
}
func supervise(mode, addr string) error {
	c := exec.Command(base+"/server", "web", mode, addr)
	c.SysProcAttr = &syscall.SysProcAttr{Credential: &syscall.Credential{Uid: 65534, Gid: 65534}}
	guardParent(c.SysProcAttr)
	c.Stderr = os.Stderr
	c.Env = []string{"PATH=/usr/bin:/bin"}
	if mode == "https" {
		for _, name := range []string{"cert.pem", "key.pem"} {
			f, e := os.Open("/etc/agenticos/chat-web/" + name)
			if e != nil {
				return e
			}
			defer f.Close()
			c.ExtraFiles = append(c.ExtraFiles, f)
		}
	}
	out, e := c.StdinPipe()
	if e != nil {
		return e
	}
	in, e := c.StdoutPipe()
	if e != nil {
		return e
	}
	if e = c.Start(); e != nil {
		return e
	}
	b := broker{make(map[string]loginSession), make(map[string][]time.Time), validLogin, agent}
	for {
		var q request
		if receive(in, &q, 12<<20) != nil || send(out, b.handle(q)) != nil {
			break
		}
	}
	out.Close()
	return c.Wait()
}

func handler(mode, addr string, call func(request) response) http.HandlerFunc {
	slots := make(chan struct{}, 6)
	return func(w http.ResponseWriter, r *http.Request) {
		h := w.Header()
		h.Set("Cache-Control", "no-store")
		h.Set("X-Content-Type-Options", "nosniff")
		h.Set("Referrer-Policy", "no-referrer")
		h.Set("Content-Security-Policy", "default-src 'self'; img-src 'self' blob:; frame-ancestors 'none'; form-action 'self'; base-uri 'none'; object-src 'none'")
		_, port, _ := net.SplitHostPort(addr)
		direct := localaccess.Direct(r, mode, port)
		if !direct && r.Host != addr {
			w.WriteHeader(403)
			return
		}
		if r.Method == "GET" {
			switch r.URL.Path {
			case "/":
				h.Set("Content-Type", "text/html; charset=utf-8")
				w.Write(html)
			case "/marked.js":
				h.Set("Content-Type", "text/javascript; charset=utf-8")
				w.Write(marked)
			case "/i18n.js":
				h.Set("Content-Type", "text/javascript; charset=utf-8")
				w.Write(languages)
			case "/mark.svg":
				h.Set("Content-Type", "image/svg+xml")
				w.Write(logo)
			case "/app.js":
				h.Set("Content-Type", "text/javascript; charset=utf-8")
				w.Write(messageComponents)
				w.Write(js)
			case "/style.css":
				h.Set("Content-Type", "text/css; charset=utf-8")
				w.Write(css)
			default:
				w.WriteHeader(404)
			}
			return
		}
		if r.Method != "POST" || r.URL.Path != "/api" || (!direct && r.Header.Get("Origin") != mode+"://"+addr) || r.Header.Get("Content-Type") != "application/json" {
			w.WriteHeader(403)
			return
		}
		select {
		case slots <- struct{}{}:
			defer func() { <-slots }()
		default:
			w.WriteHeader(429)
			return
		}
		var q request
		d := json.NewDecoder(http.MaxBytesReader(w, r.Body, 11<<20))
		if d.Decode(&q) != nil || d.Decode(new(any)) != io.EOF {
			w.WriteHeader(400)
			return
		}
		q.IP, _, _ = net.SplitHostPort(r.RemoteAddr)
		if !direct && localaccess.Loopback(q.IP) {
			q.IP = "proxy"
		}
		q.Secure = mode == "https"
		cookie := &http.Cookie{Name: "aos_chat_" + mode, Path: "/api", Secure: q.Secure, HttpOnly: true, SameSite: http.SameSiteStrictMode, MaxAge: -1}
		q.Token = ""
		if auth := r.Header.Get("Authorization"); auth != "" {
			q.Token, _ = strings.CutPrefix(auth, "Bearer ")
		} else if saved, err := r.Cookie(cookie.Name); err == nil {
			q.Token = saved.Value
		} else if q.Op == "resume" && !direct {
			h.Set("Content-Type", "application/json")
			w.WriteHeader(401)
			w.Write([]byte("{}"))
			return
		}
		res := call(q)
		if res.Token != "" {
			if q.Remember {
				cookie.Value = res.Token
				cookie.MaxAge = int(q.lifetime().Seconds())
			} else {
				h.Set("X-Chat-Session", res.Token)
			}
			http.SetCookie(w, cookie)
		} else if q.Op == "logout" || (q.Op == "resume" && res.Status == 401) {
			http.SetCookie(w, cookie)
		}
		h.Set("Content-Type", "application/json")
		if res.Status == 200 && (q.Op == "image" || q.Op == "thumbnail") {
			h.Set("Content-Type", "image/png")
		}
		w.WriteHeader(res.Status)
		w.Write(res.Body)
	}
}
func serve(mode, addr string) error {
	var lock sync.Mutex
	h := handler(mode, addr, func(q request) response {
		lock.Lock()
		defer lock.Unlock()
		var res response
		if send(os.Stdout, q) != nil || receive(os.Stdin, &res, 48<<20) != nil {
			os.Exit(1)
		}
		return res
	})
	s := http.Server{Addr: addr, Handler: h, ReadHeaderTimeout: 5 * time.Second, ReadTimeout: 30 * time.Second, WriteTimeout: 60 * time.Second, IdleTimeout: 45 * time.Second, MaxHeaderBytes: 8192}
	// 保留原來的區網綁定，只增加回送位址，不擴大到其他網卡。
	listen := func() error {
		host, port, _ := net.SplitHostPort(addr)
		if !net.ParseIP(host).IsLoopback() {
			local, err := net.Listen("tcp4", "127.0.0.1:"+port)
			if err != nil {
				return err
			}
			defer local.Close()
			if s.TLSConfig != nil {
				local = tls.NewListener(local, s.TLSConfig)
			}
			go s.Serve(local)
		}
		if s.TLSConfig != nil {
			return s.ListenAndServeTLS("", "")
		}
		return s.ListenAndServe()
	}
	if mode == "http" {
		return listen()
	}
	read := func(n uintptr) []byte {
		f := os.NewFile(n, "tls")
		defer f.Close()
		v, _ := io.ReadAll(io.LimitReader(f, 1<<20))
		return v
	}
	pair, e := tls.X509KeyPair(read(3), read(4))
	if e != nil {
		return e
	}
	s.TLSConfig = &tls.Config{Certificates: []tls.Certificate{pair}, MinVersion: tls.VersionTLS12}
	return listen()
}
func certificate(ip net.IP) error {
	dir := "/etc/agenticos/chat-web/"
	if e := os.MkdirAll(dir, 0700); e != nil {
		return e
	}
	priv, e := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if e != nil {
		return e
	}
	now := time.Now()
	cert := x509.Certificate{SerialNumber: new(big.Int).SetBytes([]byte(nonce()[:16])), Subject: pkix.Name{CommonName: "AgenticOS"}, DNSNames: []string{"localhost"}, IPAddresses: []net.IP{ip, net.IPv4(127, 0, 0, 1)}, NotBefore: now.Add(-time.Hour), NotAfter: now.AddDate(1, 0, 0), KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth}}
	der, e := x509.CreateCertificate(rand.Reader, &cert, &cert, &priv.PublicKey, priv)
	if e != nil {
		return e
	}
	key, e := x509.MarshalECPrivateKey(priv)
	if e != nil {
		return e
	}
	for name, block := range map[string]pem.Block{"key.pem": {Type: "EC PRIVATE KEY", Bytes: key}, "cert.pem": {Type: "CERTIFICATE", Bytes: der}} {
		f, e := os.OpenFile(dir+name, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
		if e != nil {
			return e
		}
		e = pem.Encode(f, &block)
		if closeErr := f.Close(); closeErr != nil {
			return closeErr
		}
		if e != nil {
			return e
		}
	}
	return nil
}
func main() {
	a := os.Args[1:]
	if len(a) == 2 && a[0] == "image" {
		if imageIO(a[1]) != nil {
			os.Exit(1)
		}
		return
	}
	if len(a) == 2 && a[0] == "certificate" && net.ParseIP(a[1]) != nil {
		if e := certificate(net.ParseIP(a[1])); e != nil {
			log.Fatal(e)
		}
		return
	}
	if len(a) != 3 || (a[1] != "http" && a[1] != "https") {
		os.Exit(2)
	}
	host, _, e := net.SplitHostPort(a[2])
	ip := net.ParseIP(host)
	if e != nil || (!ip.IsPrivate() && !ip.IsLoopback()) {
		log.Fatal("僅允許區網或本機 IP")
	}
	switch a[0] {
	case "web":
		e = serve(a[1], a[2])
	case "serve":
		if os.Getuid() != 0 {
			os.Exit(1)
		}
		e = supervise(a[1], a[2])
	default:
		e = fmt.Errorf("未知模式")
	}
	if e != nil {
		log.Fatal(e)
	}
}
