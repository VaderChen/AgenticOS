// Package localaccess 僅接受直接連到本機端點的 HTTP 或 HTTPS 請求。
package localaccess

import (
	"net"
	"net/http"
	"strings"
)

func Loopback(ip string) bool {
	return ip == "127.0.0.1" || ip == "::1"
}

func Direct(r *http.Request, scheme, port string) bool {
	peer, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil || !Loopback(peer) {
		return false
	}
	host, dst, err := net.SplitHostPort(r.Host)
	if err != nil || dst != port || (!Loopback(host) && !strings.EqualFold(host, "localhost")) {
		return false
	}
	for k := range r.Header {
		key := strings.ToLower(k)
		if key == "forwarded" || key == "x-real-ip" || strings.HasPrefix(key, "x-forwarded-") {
			return false
		}
	}
	origin := r.Header.Get("Origin")
	return (origin == "" || origin == scheme+"://"+r.Host) && r.Header.Get("Sec-Fetch-Site") != "cross-site"
}
