package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestImageChoices(t *testing.T) {
	for _, size := range []string{"512x512", "576x432", "624x416", "768x432", "432x576", "416x624", "432x768", "1024x1024", "1152x864", "1248x832", "1280x720", "864x1152", "832x1248", "720x1280"} {
		if option, valid := sizeOption(size); !valid || option != "--size "+size+" " {
			t.Fatal(size)
		}
	}
	for _, removed := range []string{"640x384", "384x640", "1280x768", "768x1280"} {
		if _, valid := sizeOption(removed); valid {
			t.Fatal(removed)
		}
	}
	if _, valid := sizeOption("768x432 --seed 1"); valid {
		t.Fatal("尺寸不能夾帶指令")
	}
	path := filepath.Join(t.TempDir(), "images.json")
	if imageModel(path) != "" {
		t.Fatal("缺少模型")
	}
	for _, name := range []string{"qwen-image-2.1-turbo", "z-image-turbo", "uncanny-chroma-v1.3-flash", "ernie-image-turbo-unfiltered-q8"} {
		if err := os.WriteFile(path, []byte(`{"model_name":"`+name+`"}`), 0600); err != nil {
			t.Fatal(err)
		}
		if imageModel(path) != name {
			t.Fatal(name)
		}
	}
}

func TestImageChoicesReady(t *testing.T) {
	root := t.TempDir() + "/"
	for slot, name := range map[string]string{"chroma": "uncanny-chroma-v1.3-flash", "ernie": "ernie-image-turbo-unfiltered-q8", "current": "ernie-image-turbo-unfiltered-q8"} {
		dir := root + slot + "/"
		if err := os.Mkdir(dir, 0700); err != nil {
			t.Fatal(err)
		}
		file := dir + "ready"
		cfg := `{"model_name":"` + name + `","diffusion_model":"` + file + `","llm":"` + file + `","vae":"` + file + `","exe":"` + file + `"}`
		if err := os.WriteFile(dir+"images.json", []byte(cfg), 0600); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(file, []byte("ok"), 0600); err != nil {
			t.Fatal(err)
		}
	}
	if got := installedImages(root); len(got) != 2 || got[0] != "uncanny-chroma-v1.3-flash" || got[1] != "ernie-image-turbo-unfiltered-q8" {
		t.Fatal(got)
	}
}

func TestPreserveOptions(t *testing.T) {
	for _, c := range []struct {
		q    request
		want string
		ok   bool
	}{
		{request{Mode: "generate"}, "", true},
		{request{Mode: "edit", KeepFace: true}, "--preserve face ", true},
		{request{Mode: "edit", KeepPose: true}, "--preserve pose ", true},
		{request{Mode: "edit", KeepFace: true, KeepPose: true, Data: []byte{1}, Size: "512x512", FaceBox: []int{10, 0, 3000, 9999}}, "--preserve both --face-box 10,0,3000,9999 ", true},
		{request{Mode: "generate", KeepPose: true}, "", false},
		{request{Mode: "chat", KeepFace: true}, "", false},
		{request{Mode: "edit", KeepFace: true, FaceBox: []int{10, 0, 3000, 9999}}, "", false},
	} {
		if got, ok := preserveOptions(c.q); got != c.want || ok != c.ok {
			t.Fatal(c, got, ok)
		}
	}
	for _, bad := range [][]int{{}, {1, 2, 3}, {10, 0, 1, 800}, {0, 0, 10001, 200}, {0, -1, 200, 800}} {
		if _, ok := preserveOptions(request{Mode: "edit", KeepFace: true, Size: "512x512", Data: []byte{1}, FaceBox: bad}); ok {
			t.Fatal(bad)
		}
	}
}
