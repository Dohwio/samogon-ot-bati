// Установка лаунчера в %LOCALAPPDATA%\SAMOGON + ярлыки.
package main

import (
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
)

func appDataDir() string {
	base := os.Getenv("LOCALAPPDATA")
	if base == "" {
		base, _ = os.UserCacheDir()
	}
	return filepath.Join(base, "SAMOGON")
}

// doInstall копирует exe в %LOCALAPPDATA%\SAMOGON, переносит config.json
// и создаёт ярлыки на рабочем столе и в меню «Пуск».
func doInstall() (string, error) {
	if runtime.GOOS != "windows" {
		return "", fmt.Errorf("установка в AppData доступна только в Windows-сборке")
	}
	src, err := os.Executable()
	if err != nil {
		return "", err
	}
	src, _ = filepath.Abs(src)
	destDir := appDataDir()
	dest := filepath.Join(destDir, filepath.Base(src))

	if strings.EqualFold(filepath.Dir(src), destDir) {
		return dest, nil // уже установлен
	}
	if err := os.MkdirAll(destDir, 0o755); err != nil {
		return "", err
	}

	// копия exe (через .tmp, чтобы не ломать существующую)
	if err := copyFile(src, dest+".tmp"); err != nil {
		return "", fmt.Errorf("не удалось скопировать: %w", err)
	}
	os.Remove(dest)
	if err := os.Rename(dest+".tmp", dest); err != nil {
		return "", err
	}

	// конфиг рядом с исходным exe (если есть) — переносим
	srcCfg := filepath.Join(filepath.Dir(src), "config.json")
	dstCfg := filepath.Join(destDir, "config.json")
	if _, err := os.Stat(srcCfg); err == nil {
		if _, err := os.Stat(dstCfg); err != nil {
			_ = copyFile(srcCfg, dstCfg)
		}
	}

	// ярлыки
	ps := fmt.Sprintf(`
$w = New-Object -ComObject WScript.Shell
$t = '%s'
$d = $w.CreateShortcut("$env:USERPROFILE\Desktop\САМОГОН ОТ БАТИ.lnk")
$d.TargetPath = $t; $d.WorkingDirectory = Split-Path $t; $d.Save()
$m = $w.CreateShortcut("$env:APPDATA\Microsoft\Windows\Start Menu\Programs\САМОГОН ОТ БАТИ.lnk")
$m.TargetPath = $t; $m.WorkingDirectory = Split-Path $t; $m.Save()
`, strings.ReplaceAll(dest, "'", "''"))
	cmd := exec.Command("powershell", "-NoProfile", "-STA", "-Command", ps)
	if out, err := cmd.CombinedOutput(); err != nil {
		return dest, fmt.Errorf("ярлыки не создались: %v (%s)", err, strings.TrimSpace(string(out)))
	}

	// папка рантаймов
	_ = os.MkdirAll(filepath.Join(destDir, "runtimes"), 0o755)
	return dest, nil
}

func copyFile(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := os.Create(dst)
	if err != nil {
		return err
	}
	defer out.Close()
	_, err = io.Copy(out, in)
	return err
}

func hInstall(w http.ResponseWriter, r *http.Request) {
	dest, err := doInstall()
	if err != nil {
		writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	writeJSON(w, map[string]any{"ok": true, "dest": dest, "dir": appDataDir()})
}

// launchInstalledUsed вызывается из -install: ставит и запускает установленную копию.
func installAndRelaunch() {
	dest, err := doInstall()
	if err != nil {
		fmt.Println("  ✗", err)
		os.Exit(1)
	}
	if _, err := os.Stat(dest); err != nil {
		fmt.Println("  ✗ копия не найдена:", dest)
		os.Exit(1)
	}
	fmt.Println("  ✓ Установлено:", dest)
	fmt.Println("  ✓ Ярлыки: рабочий стол и меню «Пуск»")
	fmt.Println()
	// если мы уже установлены — просто перезапуск не нужен
	if exe, _ := os.Executable(); exe != "" {
		if abs, _ := filepath.Abs(exe); strings.EqualFold(abs, dest) {
			return
		}
	}
	cmd := exec.Command(dest)
	cmd.SysProcAttr = detachedAttr()
	if err := cmd.Start(); err != nil {
		fmt.Println("  ✗ Не удалось запустить установленную копию:", err)
		fmt.Println("    Запусти вручную:", dest)
		return
	}
	fmt.Println("  ▶ Запускаю установленную копию…")
	os.Exit(0)
}
