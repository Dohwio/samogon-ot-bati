//go:build windows

package main

import (
	"runtime"

	webview2 "github.com/jchv/go-webview2"
	"os"
	"path/filepath"
)

// runNativeWindow opens the launcher UI in a real WebView2 window
// (a native application window, not a browser tab).
// Returns true once the user has closed the window.
func runNativeWindow(url string) bool {
	runtime.LockOSThread()

	// стабильный профиль рендера рядом с пользователем (не во временной папке)
	dataDir := ""
	if cache, err := os.UserCacheDir(); err == nil && cache != "" {
		dataDir = filepath.Join(cache, "SAMOGON", "webview2")
		_ = os.MkdirAll(dataDir, 0o755)
	}

	w := webview2.NewWithOptions(webview2.WebViewOptions{
		AutoFocus: true,
		DataPath:  dataDir,
		WindowOptions: webview2.WindowOptions{
			Title:  "САМОГОН ОТ БАТИ",
			Width:  1340,
			Height: 880,
			Center: true,
		},
	})
	if w == nil {
		return false
	}
	defer w.Destroy()

	// tells the UI it runs inside the native window (hides fake title buttons)
	w.Init(`window.__native = true;`)
	w.Navigate(url)
	w.Run()
	return true
}
