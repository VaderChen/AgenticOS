package main

import "testing"

func TestPublicProgress(t *testing.T) {
	live := map[string]any{}
	attachProgress(live, []byte(`{"phase":"thinking","reasoned":true,"summary":"公開摘要","delta":"未公開"}`))
	if live["phase"] != "thinking" || live["summary"] != "公開摘要" || live["reasoned"] != true || len(live) != 3 {
		t.Fatal(live)
	}
	attachProgress(live, []byte(`{"phase":"invalid","reasoned":true}`))
	if live["phase"] != "thinking" {
		t.Fatal(live)
	}
}
