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
	for _, name := range []string{"qwen-image-2.1-turbo", "z-image-turbo"} {
		if err := os.WriteFile(path, []byte(`{"model_name":"`+name+`"}`), 0600); err != nil {
			t.Fatal(err)
		}
		if imageModel(path) != name {
			t.Fatal(name)
		}
	}
}
