package main

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestInstalledChoices(t *testing.T) {
	root := t.TempDir() + "/"
	dir := root + "qwen-edit/"
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	file := filepath.Join(dir, "ready")
	vision := dir + "vision"
	b, _ := json.Marshal(map[string]string{"model_name": editName, "diffusion_model": file, "llm": file, "vision": vision, "vae": file, "exe": file})
	for path, data := range map[string][]byte{file: []byte("ok"), dir + "images.json": b} {
		if err := os.WriteFile(path, data, 0600); err != nil {
			t.Fatal(err)
		}
	}
	if names := installedImages(root); len(names) != 0 {
		t.Fatal(names)
	}
	if err := os.WriteFile(vision, []byte("vision"), 0600); err != nil {
		t.Fatal(err)
	}
	if names := installedImages(root); len(names) != 1 || names[0] != editName {
		t.Fatal(names)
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
