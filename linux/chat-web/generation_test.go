package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestImageChoices(t *testing.T) {
	for _, size := range []string{"512x512", "640x384", "384x640", "1024x1024", "1280x768", "768x1280"} {
		if option, valid := sizeOption(size); !valid || option != "--size "+size+" " {
			t.Fatal(size)
		}
	}
	if _, valid := sizeOption("640x384 --seed 1"); valid {
		t.Fatal("尺寸不能夾帶指令")
	}
	path := filepath.Join(t.TempDir(), "images.json")
	if imageModel(path) != "" {
		t.Fatal("缺少模型")
	}
	for _, name := range []string{"qwen-image-2.1-turbo", "z-image-turbo"} {
		if err := os.WriteFile(path, []byte(`{"model_name":"`+name+`"}`), 0600); err != nil {
			t.Fatal(err)
		}
		if imageModel(path) != name {
			t.Fatal(name)
		}
	}
}
