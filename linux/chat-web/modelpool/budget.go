//go:build linux

package main

import (
	"context"
	"encoding/json"
	"os"
	"os/exec"
	"strconv"
	"time"
)

// 只在引擎需要啟動時取樣。等候佇列及釋放另一個引擎都可能改變可用資源。
type launchBudget struct {
	ImageLimit   uint64 `json:"image_offload_limit_mib"`
	Threads      int    `json:"threads"`
	Cache        int    `json:"cache_ram_mib"`
	BlockOffload bool   `json:"host_offload_blocked"`
}

func currentBudget(ctx context.Context) launchBudget {
	ctx, cancel := context.WithTimeout(ctx, 2*time.Second)
	defer cancel()
	raw, err := exec.CommandContext(ctx, "/opt/agenticos/agenticos", "--local-ai-budget").Output()
	return parseBudget(raw, err)
}

func parseBudget(raw []byte, err error) launchBudget {
	b := launchBudget{BlockOffload: true}
	if err != nil || json.Unmarshal(raw, &b) != nil || b.Cache <= 0 || b.Threads < 0 {
		// 無法確認主記憶體狀況時，仍允許直接載入 GPU。
		return launchBudget{Cache: 128, BlockOffload: true}
	}
	return b
}

// 保留啟動器依硬體與模型設定的上限，每次從原始參數重新套用更低的建議值。
func (b launchBudget) textArgs(original []string) []string {
	args := append([]string(nil), original...)
	capFlag := func(flag string, limit int) {
		if limit <= 0 {
			return
		}
		for i := 1; i+1 < len(args); i++ {
			if args[i] != flag {
				continue
			}
			if n, err := strconv.Atoi(args[i+1]); err == nil && n > limit {
				args[i+1] = strconv.Itoa(limit)
			}
			return
		}
		args = append(args, flag, strconv.Itoa(limit))
	}
	if os.Getenv("LLAMA_ARG_THREADS") == "" && os.Getenv("LLAMA_ARG_THREADS_BATCH") == "" {
		capFlag("--threads", b.Threads)
		capFlag("--threads-batch", b.Threads)
	}
	// 大快取與對應微批次必須同時切換。啟動器只為已量測的短視窗設定提供此值。
	cache := b.Cache
	if manual := os.Getenv("LLAMA_ARG_CACHE_RAM"); manual != "" {
		cache, _ = strconv.Atoi(manual)
	} else {
		capFlag("--cache-ram", cache)
	}
	if cache >= 1536 && os.Getenv("LLAMA_ARG_BATCH") == "" && os.Getenv("LLAMA_ARG_UBATCH") == "" {
		reuse, _ := strconv.Atoi(os.Getenv("AGENTICOS_POOL_REUSE_UBATCH"))
		capFlag("--ubatch-size", reuse)
	}
	return args
}

const imageWorkspaceMiB = 2048

func (b launchBudget) canOffload(weights int) bool {
	return !b.BlockOffload && weights > 0 && uint64(weights) <= b.ImageLimit
}

func (b launchBudget) imageArgs(args []string, free, weights int) ([]string, bool) {
	if free < weights+imageWorkspaceMiB {
		// 新舊版混用或取樣失敗時，缺少上限不代表可以任意轉移權重。
		if !b.canOffload(weights) {
			if free >= 0 {
				return nil, false
			}
			// 顯存未知時仍可直接嘗試 GPU，禁止改用主記憶體。
		} else {
			args = append(args, "--offload-to-cpu")
		}
	}
	if b.Threads > 0 {
		args = append(args, "--threads", strconv.Itoa(b.Threads))
	}
	return args, true
}
