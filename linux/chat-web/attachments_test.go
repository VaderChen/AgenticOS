package main

import (
	"encoding/json"
	"strings"
	"testing"
)

func TestProviderFeatures(t *testing.T) {
	var p replyProfile
	if err := json.Unmarshal([]byte(`{"group":"local","local_chat_enabled":false,"local_images_enabled":true,"image_models":["example"]}`), &p); err != nil {
		t.Fatal(err)
	}
	chat := request{Mode: "chat", Text: "hi"}
	edit := request{Mode: "edit"}
	if p.disabled(chat) == "" || p.disabled(edit) != "" || len(p.Images) != 1 {
		t.Fatal(p)
	}
	if p.disabled(request{Mode: "chat", Text: "/plans"}) != "" || p.disabled(request{Mode: "chat", Text: "/plans", File: "x"}) == "" {
		t.Fatal("plan command")
	}
	p.Group = "account"
	*p.LocalImages = false
	if p.disabled(chat) != "" || p.disabled(edit) == "" || p.disabled(request{Mode: "generate"}) == "" {
		t.Fatal("feature isolation")
	}
}
func TestAttachmentNames(t *testing.T) {
	for _, name := range []string{"../sales.csv", "\n/測試\n.exe", strings.Repeat("報", 200), ".bashrc"} {
		got := attachmentName(name)
		if got == "" || len(got) > 99 || strings.ContainsAny(got, "/\n\r") || strings.HasPrefix(got, ".") || attachmentName(got) != got {
			t.Fatal(got)
		}
	}
}
