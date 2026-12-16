package main

import (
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
