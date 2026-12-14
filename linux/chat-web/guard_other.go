//go:build !linux

package main

import "syscall"

func guardParent(a *syscall.SysProcAttr) { panic("僅供 AgenticOS Linux 使用") }
