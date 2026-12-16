package main

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func TestAccess(t *testing.T) {
	count := 0
	b := broker{map[string]loginSession{}, map[string][]time.Time{}, func(q request) bool { return q.User == "test" && q.Password == "測試" }, func(q request) response { count++; return ok() }}
	h := handler("https", "127.0.0.1:8443", b.handle)
	post := func(origin, token, s string, want int) string {
		r := httptest.NewRequest("POST", "https://127.0.0.1:8443/api", strings.NewReader(s))
		r.Header.Set("Content-Type", "application/json")
		r.Header.Set("Origin", origin)
		r.Header.Set("Authorization", "Bearer "+token)
		w := httptest.NewRecorder()
		h(w, r)
		if w.Code != want {
			t.Fatalf("got %d want %d", w.Code, want)
		}
		return w.Header().Get("X-Chat-Session")
	}
	origin := "https://127.0.0.1:8443"
	login := "{\"op\":\"login\",\"user\":\"test\",\"password\":\"測試\"}"
	post(origin, "", "{}", 401)
	post("http://127.0.0.1:8080", "", login, 403)
	token := post(origin, "", login, 200)
	if len(token) != 64 {
		t.Fatal("session")
	}
	post(origin, token, "{}", http.StatusOK)
	post(origin, token, "{\"op\":\"logout\"}", 200)
	post(origin, token, "{}", 401)
	token = post(origin, "", login, 200)
	b.sessions[token] = loginSession{expires: time.Now().Add(-time.Second)}
	post(origin, token, "{}", 401)
	for range 5 {
		post(origin, "", "{\"op\":\"login\"}", 401)
	}
	post(origin, "", login, 429)
	if count != 1 {
		t.Fatal(count)
	}
}

func TestRemember(t *testing.T) {
	for _, mode := range []string{"http", "https"} {
		b := broker{map[string]loginSession{}, map[string][]time.Time{}, func(request) bool { return true }, func(request) response { return ok() }}
		h := handler(mode, "127.0.0.1:8080", b.handle)
		var cookie *http.Cookie
		post := func(body string, status int) *httptest.ResponseRecorder {
			url := mode + "://127.0.0.1:8080"
			r := httptest.NewRequest("POST", url+"/api", strings.NewReader(body))
			r.Header.Set("Origin", url)
			r.Header.Set("Content-Type", "application/json")
			if cookie != nil {
				r.AddCookie(cookie)
			}
			w := httptest.NewRecorder()
			h(w, r)
			if w.Code != status {
				t.Fatal(w.Code)
			}
			return w
		}
		post(`{"op":"resume"}`, 401)
		if (request{Secure: mode == "https"}).lifetime() != 30*time.Minute {
			t.Fatal("未勾選記住我時應維持 30 分鐘")
		}
		started := time.Now()
		w := post(`{"op":"login","remember":true,"secure":true}`, 200)
		cookie = w.Result().Cookies()[0]
		age := 8 * 60 * 60
		if mode == "https" {
			age = 604800
		}
		expires := b.sessions[cookie.Value].expires
		duration := time.Duration(age) * time.Second
		if expires.Before(started.Add(duration)) || expires.After(time.Now().Add(duration)) {
			t.Fatal("伺服器期限與 Cookie 不符", mode)
		}
		if cookie.MaxAge != age || cookie.Secure != (mode == "https") || !cookie.HttpOnly || cookie.SameSite != http.SameSiteStrictMode || w.Header().Get("X-Chat-Session") != "" {
			t.Fatal(mode)
		}
		if resumed := post(`{"op":"resume"}`, 200); resumed.Body.String() != w.Body.String() || !strings.Contains(resumed.Body.String(), "preferences") {
			t.Fatal("偏好識別碼不一致")
		}
		if post(`{"op":"logout"}`, 200).Result().Cookies()[0].MaxAge >= 0 {
			t.Fatal("logout")
		}
		post(`{"op":"resume"}`, 401)
	}
}

func TestLocalChatAccess(t *testing.T) {
	for _, scheme := range []string{"http", "https"} {
		b := broker{map[string]loginSession{}, map[string][]time.Time{}, func(request) bool { return false }, func(request) response { return ok() }}
		h := handler(scheme, "192.168.1.12:8080", b.handle)
		for _, tc := range []struct {
			host, peer, origin, forwarded, op string
			want                              int
		}{
			{"localhost", "127.0.0.1", "", "", "resume", 200},
			{"127.0.0.1", "127.0.0.1", scheme + "://127.0.0.1:8080", "", "state", 200},
			{"localhost", "192.168.1.15", "", "", "resume", 403},
			{"localhost", "127.0.0.1", "https://example.org", "", "state", 403},
			{"localhost", "127.0.0.1", "", "10.0.0.1", "state", 403},
			{"192.168.1.12", "192.168.1.15", scheme + "://192.168.1.12:8080", "127.0.0.1", "state", 401},
		} {
			r := httptest.NewRequest("POST", scheme+"://"+tc.host+":8080/api", strings.NewReader(`{"op":"`+tc.op+`","IP":"127.0.0.1"}`))
			r.RemoteAddr = tc.peer + ":22123"
			r.Header.Set("Content-Type", "application/json")
			r.Header.Set("Origin", tc.origin)
			if tc.forwarded != "" {
				r.Header.Set("X-Forwarded-For", tc.forwarded)
			}
			w := httptest.NewRecorder()
			h(w, r)
			if w.Code != tc.want || w.Header().Get("X-Chat-Session") != "" || len(w.Result().Cookies()) > 0 {
				t.Fatalf("%s %+v status=%d", scheme, tc, w.Code)
			}
		}
	}
}
