package main

import (
	"bytes"
	"context"
	"crypto/tls"
	"encoding/json"
	"encoding/pem"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
	"time"
	"yourdesk/internal/security"

	"github.com/coder/websocket"
	"yourdesk/internal/p2p"
	"yourdesk/internal/signaling"
)

func TestSignalSettings(t *testing.T) {
	path := t.TempDir() + "/server"
	if endpoint, err := signalURL(path); err != nil || endpoint != "wss://desktop.mars-cloud.com:8080/ws" {
		t.Fatal("預設配對站與獨立版不符")
	}

	for _, s := range []string{"", "http://localhost", "ws://localhost", "wss://user@localhost", "wss://a\nhttps://b", strings.Repeat("x", 2049)} {
		if err := os.WriteFile(path, []byte(s), 0600); err != nil {
			t.Fatal(err)
		}
		if _, err := signalURL(path); err == nil {
			t.Fatal("不應接受無效設定")
		}
	}
	for _, id := range []string{"YD-AAAA", "YD-0000-AAAA-AAAA-AAAA-AAAA", "YD-AAAA-AAAA-AAAA-AAAA-AAAA:80"} {
		if deviceRoom.MatchString(id) {
			t.Fatal(id)
		}
	}
}

// 僅在本機轉送已簽章的訊號，影像必須走真正的 WebRTC 通道。
func TestUIDSession(t *testing.T) {
	const uid = "YD-ABCD-EFGH-IJKL-MNOP-234A"
	t.Setenv("HOME", t.TempDir())
	t.Setenv("XDG_CONFIG_HOME", t.TempDir())
	const password = "fixture-remote-082"
	if err := setDefaultKey(strings.NewReader(password + strings.Repeat("\x00", 64-len(password)))); err != nil {
		t.Fatal(err)
	}
	hostKey, err := defaultKey()
	if err != nil {
		t.Fatal(err)
	}
	secret, err := security.DecodeSecret(password)
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 40*time.Second)
	defer cancel()
	offers, answers := make(chan []byte, 4), make(chan []byte, 4)
	server := httptest.NewUnstartedServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		conn, err := websocket.Accept(w, r, &websocket.AcceptOptions{OriginPatterns: []string{"yourdesk.local"}})
		if err != nil {
			return
		}
		defer conn.CloseNow()
		read := func() (signaling.Envelope, []byte) {
			_, data, err := conn.Read(ctx)
			var msg signaling.Envelope
			if err != nil || json.Unmarshal(data, &msg) != nil || msg.Room != uid || msg.Verify(secret) != nil {
				return signaling.Envelope{}, nil
			}
			return msg, data
		}
		join, _ := read()
		if join.Kind != signaling.KindJoin {
			return
		}
		send, receive := offers, answers
		if join.Role == signaling.RoleViewer {
			send, receive = answers, offers
		} else if join.Role != signaling.RoleHost {
			return
		}
		go func() {
			for {
				msg, b := read()
				if b == nil || msg.Role != join.Role || msg.Verify([]byte("wrong")) == nil {
					return
				}
				select {
				case send <- b:
				case <-ctx.Done():
					return
				}
			}
		}()
		for {
			select {
			case data := <-receive:
				if conn.Write(ctx, websocket.MessageText, data) != nil {
					return
				}
			case <-ctx.Done():
				return
			}
		}
	}))
	server.TLS = &tls.Config{MinVersion: tls.VersionTLS13}
	server.StartTLS()
	defer server.Close()
	defer cancel()
	dir := t.TempDir()
	if err := os.WriteFile(dir+"/ca", pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: server.Certificate().Raw}), 0600); err != nil {
		t.Fatal(err)
	}
	t.Setenv("YOURDESK_TLS_CA", dir+"/ca")
	endpoint := "wss" + strings.TrimPrefix(server.URL, "https") + "/ws"
	if err := os.WriteFile(dir+"/signal", []byte(endpoint+"\n"), 0600); err != nil {
		t.Fatal(err)
	}
	engine, desktop := net.Pipe()
	defer desktop.Close()
	desktop.SetDeadline(time.Now().Add(38 * time.Second))
	go func() {
		defer engine.Close()
		if err := shareByUID(ctx, desktopHost{engine, engine}, endpoint, uid, hostKey); err != nil && ctx.Err() == nil {
			t.Log(err)
		}
	}()
	var packet [8]byte
	var id strings.Builder
	for i := 0; i < 4; i++ {
		if _, err := io.ReadFull(desktop, packet[:]); err != nil || packet[0] != 'U' {
			t.Fatal("未收到 ID", err)
		}
		id.Write(packet[1:])
	}
	if id.String() != uid+"\x00" {
		t.Fatal("ID 不符")
	}
	client, err := dialViewer(ctx, strings.ToLower(uid), dir+"/signal", secret)
	if err != nil {
		t.Fatal(err)
	}
	defer client.Close()
	frames := make(chan p2p.Frame, 1)
	peer, err := p2p.NewViewer(ctx, client, func(f p2p.Frame) {
		select {
		case frames <- f:
		default:
		}
	}, func(p2p.Control) {})
	if err != nil {
		t.Fatal(err)
	}
	defer peer.Close()
	if _, err := io.ReadFull(desktop, packet[:]); err != nil || packet[0] != 'A' {
		t.Fatal("未完成連線", err)
	}
	if _, err := io.ReadFull(desktop, packet[:]); err != nil || packet[0] != 'F' {
		t.Fatal("未要求畫面", err)
	}
	if _, err := desktop.Write(append([]byte{'F', 0, 16, 0, 16, 0, 0, 0}, make([]byte, 16*16*3)...)); err != nil {
		t.Fatal(err)
	}
	select {
	case f := <-frames:
		if f.Width != 16 || f.Height != 16 || !f.Keyframe || len(f.JPEG) == 0 {
			t.Fatal("影像不符")
		}
	case <-ctx.Done():
		t.Fatal(ctx.Err())
	}
}

func TestDefaultPassword(t *testing.T) {
	t.Setenv("XDG_CONFIG_HOME", t.TempDir())
	t.Setenv("HOME", t.TempDir())
	for _, password := range []string{"sample-1234", strings.Repeat("z", 63)} {
		var reply strings.Builder
		if err := deviceInfo("--save-password", strings.NewReader(password+strings.Repeat("\x00", 64-len(password))), &reply); err != nil {
			t.Fatal(err)
		}
		expected, _ := security.DecodeSecret(password)
		got, err := defaultKey()
		if err != nil || !bytes.Equal(got, expected) || !strings.HasPrefix(reply.String(), "1") || strings.Contains(reply.String(), password) {
			t.Fatal("密碼與原生驗證格式不符")
		}
		if setDefaultKey(strings.NewReader("short"+strings.Repeat("\x00", 59))) == nil {
			t.Fatal("短密碼不得覆蓋原密碼")
		}
		if again, err := defaultKey(); err != nil || !bytes.Equal(again, expected) {
			t.Fatal("原金鑰未保留")
		}
	}
	if setDefaultKey(nil) != nil {
		t.Fatal("無法清除預設密碼")
	}
	if _, err := defaultKey(); !os.IsNotExist(err) {
		t.Fatal("密碼未移除")
	}
}
