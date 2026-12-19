//go:build !windows

package main

import "syscall"

func detachedAttr() *syscall.SysProcAttr { return nil }

// openURL is a no-op outside Windows (used by the sandbox preview).
func openURL(u string) {}

// runNativeWindow: no native window outside Windows — preview serves HTTP only.
func runNativeWindow(url string) bool { return false }
