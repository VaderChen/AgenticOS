package main

import "syscall"

func guardParent(a *syscall.SysProcAttr) { a.Pdeathsig = syscall.SIGTERM }
