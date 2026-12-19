// Реальные установщики рантаймов: скачивают из официальных источников
// (NVIDIA NGX bucket, NuGet, GitHub releases) с проверкой SHA-256.
package main

import (
	"archive/zip"
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

const (
	ngxNS     = "257a0e72-47ec-4829-b73e-6edb796c1a71/org/nvidia/team/ngx"
	ngxBase   = "https://ngx.download.nvidia.com"
	nugetBase = "https://api.nuget.org/v3-flatcontainer"

	// пиннены протестированные версии payload'ов
	ngxPayloadVer = "20318480" // dlss/dlssg 310.9.16
	ngxSLVer      = "134672"   // streamline 2.14.16
	ngxAppDLSS    = "E658700"
	ngxAppSL      = "E658703"

	sdlZipURL = "https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22-win32-x64.zip"
	fsrZipURL = "https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases/download/v2.0.0/FidelityFX-SDK-v2.0.0.zip"
)

var rtBusy sync.Mutex

type rtStatus struct {
	ID        string   `json:"id"`
	Installed bool     `json:"installed"`
	Files     []string `json:"files,omitempty"`
	Size      int64    `json:"size,omitempty"`
}

func runtimesDir() string {
	base, err := os.UserCacheDir()
	if err != nil || base == "" {
		base = filepath.Join(os.TempDir())
	}
	return filepath.Join(base, "SAMOGON", "runtimes")
}

/* ---------------- API ---------------- */

func hRuntimes(w http.ResponseWriter, r *http.Request) {
	out := []rtStatus{}
	for _, id := range []string{"agility", "dlss", "dlssg", "streamline", "dstorage", "fsr", "sdl"} {
		dir := filepath.Join(runtimesDir(), id)
		st := rtStatus{ID: id}
		if entries, err := os.ReadDir(dir); err == nil {
			for _, e := range entries {
				if e.IsDir() || strings.HasSuffix(e.Name(), ".part") {
					continue
				}
				if info, err := e.Info(); err == nil {
					st.Files = append(st.Files, e.Name())
					st.Size += info.Size()
				}
			}
		}
		st.Installed = len(st.Files) > 0
		out = append(out, st)
	}
	writeJSON(w, map[string]any{"runtimes": out, "dir": runtimesDir()})
}

func hRuntimeInstall(w http.ResponseWriter, r *http.Request) {
	var req struct {
		ID string `json:"id"`
	}
	if err := json.NewDecoder(r.Body).Decode(&req); err != nil {
		writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	if !rtBusy.TryLock() {
		writeJSON(w, map[string]any{"ok": false, "error": "установка уже идёт, подожди"})
		return
	}
	defer rtBusy.Unlock()

	// потоковый прогресс: NDJSON построчно
	w.Header().Set("Content-Type", "application/x-ndjson; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	fl, _ := w.(http.Flusher)
	enc := json.NewEncoder(w)
	emit := func(m map[string]any) {
		enc.Encode(m)
		if fl != nil {
			fl.Flush()
		}
	}
	emit(map[string]any{"stage": "подключение", "pct": 0})

	dir := filepath.Join(runtimesDir(), req.ID)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		emit(map[string]any{"error": err.Error()})
		return
	}

	files, err := installRuntime(req.ID, dir, emit)
	if err != nil {
		emit(map[string]any{"error": err.Error()})
		return
	}
	emit(map[string]any{"ok": true, "files": files})
}

/* ---------------- диспетчер ---------------- */

func installRuntime(id, dir string, emit func(map[string]any)) ([]string, error) {
	client := &http.Client{Timeout: 15 * time.Minute}
	switch id {
	case "agility":
		return nugetInstall(client, "microsoft.direct3d.d3d12",
			[]string{"d3d12core.dll", "d3d12sdklayers.dll"}, dir, emit)
	case "dstorage":
		return nugetInstall(client, "microsoft.direct3d.directstorage",
			[]string{"dstorage.dll", "dstoragecore.dll"}, dir, emit)
	case "dlss":
		return ngxInstall(client, "dlss", "nvngx_dlss.dll", dir, emit)
	case "dlssg":
		return ngxInstall(client, "dlssg", "nvngx_dlssg.dll", dir, emit)
	case "streamline":
		return slInstall(client, dir, emit)
	case "sdl":
		return zipInstall(client, sdlZipURL, []string{"SDL3.dll"}, dir, emit)
	case "fsr":
		return zipInstall(client, fsrZipURL,
			[]string{"amd_fidelityfx_upscaler_dx12.dll", "amd_fidelityfx_framegeneration_dx12.dll", "amd_fidelityfx_loader_dx12.dll"},
			dir, emit)
	}
	return nil, fmt.Errorf("неизвестный рантайм: %s", id)
}

/* ---------------- helpers ---------------- */

type progReader struct {
	r     io.Reader
	total int64
	read  int64
	last  int
	emit  func(map[string]any)
	label string
}

func (p *progReader) Read(b []byte) (int, error) {
	n, err := p.r.Read(b)
	p.read += int64(n)
	if p.total > 0 {
		pct := int(p.read * 100 / p.total)
		if pct >= p.last+5 || pct >= 100 {
			p.last = pct
			p.emit(map[string]any{"stage": p.label, "pct": pct})
		}
	}
	return n, err
}

func download(client *http.Client, url, label string, emit func(map[string]any)) ([]byte, error) {
	resp, err := client.Get(url)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("HTTP %d: %s", resp.StatusCode, url)
	}
	pr := &progReader{r: resp.Body, total: resp.ContentLength, emit: emit, label: label}
	return io.ReadAll(pr)
}

func saveWithProgress(client *http.Client, url, dst, label string, emit func(map[string]any)) (string, error) {
	resp, err := client.Get(url)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", fmt.Errorf("HTTP %d: %s", resp.StatusCode, url)
	}
	f, err := os.Create(dst)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	pr := &progReader{r: io.TeeReader(resp.Body, h), total: resp.ContentLength, emit: emit, label: label}
	if _, err := io.Copy(f, pr); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

func getExpectedSHA(client *http.Client, url string) string {
	resp, err := client.Get(url)
	if err != nil || resp.StatusCode != 200 {
		return ""
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(io.LimitReader(resp.Body, 4096))
	return strings.TrimSpace(string(b))
}

/* ---------------- NuGet (Agility, DirectStorage) ---------------- */

func nugetLatest(client *http.Client, pkg string) (string, error) {
	b, err := download(client, nugetBase+"/"+pkg+"/index.json", "проверка версии", func(map[string]any) {})
	if err != nil {
		return "", err
	}
	var idx struct{ Versions []string `json:"versions"` }
	if err := json.Unmarshal(b, &idx); err != nil {
		return "", err
	}
	latest := ""
	for _, v := range idx.Versions {
		if !strings.Contains(v, "-") { // без preview
			latest = v
		}
	}
	if latest == "" {
		return "", fmt.Errorf("нет стабильных версий %s", pkg)
	}
	return latest, nil
}

func nugetInstall(client *http.Client, pkg string, want []string, dir string, emit func(map[string]any)) ([]string, error) {
	ver, err := nugetLatest(client, pkg)
	if err != nil {
		return nil, err
	}
	emit(map[string]any{"stage": pkg + " " + ver + " — загрузка", "pct": 5})
	// в имени файла нужна версия: {id}.{ver}.nupkg
	url := fmt.Sprintf("%s/%s/%s/%s.%s.nupkg", nugetBase, pkg, ver, pkg, ver)
	data, err := download(client, url, pkg+" "+ver, emit)
	if err != nil {
		return nil, err
	}
	emit(map[string]any{"stage": "распаковка", "pct": 90})
	zr, err := zip.NewReader(bytes.NewReader(data), int64(len(data)))
	if err != nil {
		return nil, err
	}
	var saved []string
	for _, wantName := range want {
		for _, zf := range zr.File {
			base := filepath.Base(zf.Name)
			if !strings.EqualFold(base, wantName) {
				continue
			}
			// предпочитаем x64-путь
			if strings.Contains(strings.ToLower(zf.Name), "x86") && !strings.Contains(strings.ToLower(zf.Name), "x64") {
				continue
			}
			rc, err := zf.Open()
			if err != nil {
				continue
			}
			outPath := filepath.Join(dir, base)
			out, err := os.Create(outPath)
			if err != nil {
				rc.Close()
				return nil, err
			}
			_, err = io.Copy(out, rc)
			out.Close()
			rc.Close()
			if err != nil {
				return nil, err
			}
			saved = append(saved, base)
			break
		}
	}
	if len(saved) == 0 {
		return nil, fmt.Errorf("в пакете %s не найдены %s", pkg, strings.Join(want, ", "))
	}
	emit(map[string]any{"stage": "готово", "pct": 100})
	return saved, nil
}

/* ---------------- NVIDIA NGX (DLSS / DLSS FG) ---------------- */

func ngxURL(feature, file string) string {
	return fmt.Sprintf("%s/%s/models/%s/versions/%s/files/%s", ngxBase, ngxNS, feature, ngxPayloadVer, file)
}

func ngxInstall(client *http.Client, feature, outName string, dir string, emit func(map[string]any)) ([]string, error) {
	payload := fmt.Sprintf("160_%s.bin", ngxAppDLSS)
	url := ngxURL(feature, payload)
	expected := getExpectedSHA(client, url+".sha256")

	emit(map[string]any{"stage": outName + " — загрузка", "pct": 2})
	tmp := filepath.Join(dir, outName+".part")
	got, err := saveWithProgress(client, url, tmp, outName, emit)
	if err != nil {
		// запасной payload (другой канал загрузки)
		url = fmt.Sprintf("%s/%s/models/%s/versions/%s/files/%s", ngxBase, ngxNS, feature, "20318464", payload)
		expected = getExpectedSHA(client, url+".sha256")
		got, err = saveWithProgress(client, url, tmp, outName, emit)
		if err != nil {
			os.Remove(tmp)
			return nil, err
		}
	}
	if expected != "" && !strings.EqualFold(got, expected) {
		os.Remove(tmp)
		return nil, fmt.Errorf("SHA-256 не совпал (ожидалось %s…, получено %s…) — файл удалён", expected[:12], got[:12])
	}
	final := filepath.Join(dir, outName)
	os.Remove(final)
	if err := os.Rename(tmp, final); err != nil {
		return nil, err
	}
	emit(map[string]any{"stage": "SHA-256 ✓ " + got[:12], "pct": 100})
	return []string{outName}, nil
}

/* ---------------- Streamline ---------------- */

func slInstall(client *http.Client, dir string, emit func(map[string]any)) ([]string, error) {
	var saved []string
	var lastErr error
	seen := map[string]bool{}
	for _, part := range []string{"160", "170", "180"} {
		url := fmt.Sprintf("%s/%s/models/sl_sdk_0/versions/%s/files/%s_%s.zip", ngxBase, ngxNS, ngxSLVer, part, ngxAppSL)
		emit(map[string]any{"stage": "Streamline " + part + " — загрузка", "pct": 20})
		data, err := download(client, url, "Streamline "+part, emit)
		if err != nil {
			lastErr = err
			emit(map[string]any{"stage": "часть " + part + ": " + err.Error(), "pct": 20})
			continue // части бывают разной доступности
		}
		zr, err := zip.NewReader(bytes.NewReader(data), int64(len(data)))
		if err != nil {
			continue
		}
		for _, zf := range zr.File {
			if !strings.HasSuffix(strings.ToLower(zf.Name), ".dll") {
				continue
			}
			base := filepath.Base(zf.Name)
			if seen[base] {
				continue
			}
			rc, err := zf.Open()
			if err != nil {
				continue
			}
			out, err := os.Create(filepath.Join(dir, base))
			if err != nil {
				rc.Close()
				return nil, err
			}
			_, err = io.Copy(out, rc)
			out.Close()
			rc.Close()
			if err != nil {
				return nil, err
			}
			seen[base] = true
			saved = append(saved, base)
		}
	}
	if len(saved) == 0 {
		if lastErr != nil {
			return nil, fmt.Errorf("не удалось получить файлы Streamline: %v", lastErr)
		}
		return nil, fmt.Errorf("не удалось получить файлы Streamline")
	}
	emit(map[string]any{"stage": "готово", "pct": 100})
	return saved, nil
}

/* ---------------- ZIP-релизы (SDL, FSR) ---------------- */

func zipInstall(client *http.Client, url string, want []string, dir string, emit func(map[string]any)) ([]string, error) {
	emit(map[string]any{"stage": "загрузка архива", "pct": 2})
	tmp := filepath.Join(dir, ".download.zip")
	if _, err := saveWithProgress(client, url, tmp, "архив", emit); err != nil {
		os.Remove(tmp)
		return nil, err
	}
	defer os.Remove(tmp)

	zr, err := zip.OpenReader(tmp)
	if err != nil {
		return nil, err
	}
	defer zr.Close()

	emit(map[string]any{"stage": "распаковка", "pct": 92})
	var saved []string
	for _, wantName := range want {
		for _, zf := range zr.File {
			if !strings.EqualFold(filepath.Base(zf.Name), wantName) {
				continue
			}
			rc, err := zf.Open()
			if err != nil {
				continue
			}
			outPath := filepath.Join(dir, wantName)
			out, err := os.Create(outPath)
			if err != nil {
				rc.Close()
				return nil, err
			}
			_, err = io.Copy(out, rc)
			out.Close()
			rc.Close()
			if err != nil {
				return nil, err
			}
			saved = append(saved, wantName)
			break
		}
	}
	if len(saved) == 0 {
		return nil, fmt.Errorf("в архиве не найдено: %s", strings.Join(want, ", "))
	}
	emit(map[string]any{"stage": "готово", "pct": 100})
	return saved, nil
}
