//go:build linux

package main

import (
	"context"
	"os"
	"slices"
	"testing"
)

func TestImageBudget(t *testing.T) {
	for _, c := range []struct {
		free                     int
		blocked, allowed, stream bool
	}{
		{8192, true, true, false}, {8191, true, false, false}, {8191, false, true, true},
		{-1, true, true, false}, {-1, false, true, true}, {8192, false, true, false},
	} {
		b := launchBudget{BlockOffload: c.blocked, Threads: 3, ImageLimit: 6144}
		args, ok := b.imageArgs([]string{"run"}, c.free, 6144)
		if ok != c.allowed || slices.Contains(args, "--offload-to-cpu") != c.stream || ok && !slices.Equal(args[len(args)-2:], []string{"--threads", "3"}) {
			t.Fatal(c, args, ok)
		}
	}
}

func TestImageWeightLimit(t *testing.T) {
	for _, c := range []struct {
		raw             string
		free            int
		allowed, stream bool
	}{
		{`{"cache_ram_mib":128,"host_offload_blocked":false}`, 1000, false, false},
		{`{"cache_ram_mib":128,"host_offload_blocked":false,"image_offload_limit_mib":6143}`, 8191, false, false},
		{`{"cache_ram_mib":128,"host_offload_blocked":false,"image_offload_limit_mib":6143}`, -1, true, false},
		{`{"cache_ram_mib":128,"host_offload_blocked":false,"image_offload_limit_mib":6144}`, 8191, true, true},
		{`{"cache_ram_mib":128,"host_offload_blocked":false,"image_offload_limit_mib":0}`, 8192, true, false},
		{`{"cache_ram_mib":128,"host_offload_blocked":true,"image_offload_limit_mib":9999}`, 8191, false, false},
	} {
		args, ok := parseBudget([]byte(c.raw), nil).imageArgs([]string{"run"}, c.free, 6144)
		if ok != c.allowed || slices.Contains(args, "--offload-to-cpu") != c.stream {
			t.Fatal(c, args, ok)
		}
	}
}

func TestBudgetRecovery(t *testing.T) {
	for _, key := range []string{"LLAMA_ARG_THREADS", "LLAMA_ARG_THREADS_BATCH", "LLAMA_ARG_CACHE_RAM"} {
		t.Setenv(key, "")
	}
	base := []string{"llama", "--threads", "8", "--threads-batch", "2", "--cache-ram", "1536"}
	tight := launchBudget{Threads: 3, Cache: 128}
	if got := tight.textArgs(base); !slices.Equal(got, []string{"llama", "--threads", "3", "--threads-batch", "2", "--cache-ram", "128"}) {
		t.Fatal(got)
	}
	if got := (launchBudget{Cache: 1536}).textArgs(base); !slices.Equal(got, []string{"llama", "--threads", "8", "--threads-batch", "2", "--cache-ram", "1536"}) {
		t.Fatal(got)
	}
	if got := tight.textArgs([]string{"llama"}); !slices.Equal(got, []string{"llama", "--threads", "3", "--threads-batch", "3", "--cache-ram", "128"}) {
		t.Fatal(got)
	}
	t.Setenv("LLAMA_ARG_THREADS_BATCH", "2")
	t.Setenv("LLAMA_ARG_CACHE_RAM", "1536")
	if got := tight.textArgs(base); !slices.Equal(got, base) {
		t.Fatal(got)
	}
}

func TestBudgetSample(t *testing.T) {
	for _, raw := range []string{"", "null", "{}", `{"cache_ram_mib":128}`, `{"host_offload_blocked":false,"threads":-1,"cache_ram_mib":1536}`} {
		if !parseBudget([]byte(raw), nil).BlockOffload {
			t.Fatal(raw)
		}
	}
	if !parseBudget(nil, context.DeadlineExceeded).BlockOffload {
		t.Fatal("逾時後仍允許轉移權重")
	}
	if got := parseBudget([]byte(`{"cache_ram_mib":1536,"host_offload_blocked":false,"threads":null}`), nil); got != (launchBudget{Cache: 1536}) {
		t.Fatal(got)
	}
}

func TestInstalledBudget(t *testing.T) {
	if os.Getenv("AGENTICOS_TEST_INSTALLED_BUDGET") != "1" {
		t.Skip("僅在隔離環境執行")
	}
	b := currentBudget(context.Background())
	if b.Threads != 1 {
		t.Fatalf("單 CPU 配額應限制為一條執行緒，實際為 %+v", b)
	}
}

func TestProfileReload(t *testing.T) {
	for _, key := range []string{"LLAMA_ARG_THREADS", "LLAMA_ARG_THREADS_BATCH", "LLAMA_ARG_CACHE_RAM", "LLAMA_ARG_BATCH", "LLAMA_ARG_UBATCH"} {
		t.Setenv(key, "")
	}
	t.Setenv("AGENTICOS_POOL_REUSE_UBATCH", "1280")
	base := []string{"run", "--ubatch-size", "2048", "--cache-ram", "1536"}
	before := slices.Clone(base)
	tight := launchBudget{Threads: 1, Cache: 128}
	free := launchBudget{Cache: 1536}
	for _, b := range []launchBudget{tight, free, tight, free} {
		got := b.textArgs(base)
		want := []string{"run", "--ubatch-size", "1280", "--cache-ram", "1536"}
		if b == tight {
			want = []string{"run", "--ubatch-size", "2048", "--cache-ram", "128", "--threads", "1", "--threads-batch", "1"}
		}
		if !slices.Equal(got, want) || !slices.Equal(before, base) {
			t.Fatal(b, got, base)
		}
	}
	for _, key := range []string{"LLAMA_ARG_BATCH", "LLAMA_ARG_UBATCH"} {
		t.Setenv(key, "2048")
		if got := free.textArgs(base); !slices.Equal(got, base) {
			t.Fatal(key, got)
		}
		t.Setenv(key, "")
	}
	t.Setenv("LLAMA_ARG_CACHE_RAM", "1536")
	t.Setenv("LLAMA_ARG_THREADS", "5")
	if got := tight.textArgs(base); !slices.Equal(got, []string{"run", "--ubatch-size", "1280", "--cache-ram", "1536"}) {
		t.Fatal(got)
	}
	t.Setenv("AGENTICOS_POOL_REUSE_UBATCH", "")
	if got := free.textArgs(base); !slices.Equal(got, base) {
		t.Fatal(got)
	}
}
