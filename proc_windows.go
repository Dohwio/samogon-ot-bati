//go:build windows

package main

import (
	"os/exec"
	"syscall"
)

// detachedAttr lets the game keep running independently of the launcher console.
func detachedAttr() *syscall.SysProcAttr {
	return &syscall.SysProcAttr{
		CreationFlags: 0x00000008 | 0x00000200, // DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP
	}
}

// openURL opens a URL in the default browser (Windows).
func openURL(u string) {
	exec.Command("rundll32", "url.dll,FileProtocolHandler", u).Start()
}
