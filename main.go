// SAMOGON OT BATI — core of the launcher.
// Embeds the UI, serves it on localhost, talks to the browser via /api/*,
// and actually launches the game executable the user points at.
package main

import (
	"embed"
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"syscall"
	"time"
)

//go:embed index.html cover.jpg
var assets embed.FS

const appVersion = "1.2.0"

type Config struct {
	GameDir string         `json:"gameDir"`
	Exe     string         `json:"exe"`
	Extra   map[string]any `json:"extra,omitempty"`
}

type exeInfo struct {
	Name string `json:"name"`
	Size int64  `json:"size"`
}

var (
	cfgPath string

	stateMu    sync.Mutex
	curCmd     *exec.Cmd
	curPid     int
	curExe     string
	lastExit   int
	lastExitOK bool // был ли хоть один завершённый процесс
)

func main() {
	addr := flag.String("addr", "127.0.0.1:17777", "address to listen on")
	noBrowser := flag.Bool("nobrowser", false, "do not open the system browser")
	install := flag.Bool("install", false, "установить в %LOCALAPPDATA%\\SAMOGON и запустить")
	flag.Parse()

	if *install {
		fmt.Println("  Установка в %LOCALAPPDATA%\\SAMOGON …")
		fmt.Println()
		installAndRelaunch() // при успехе запускает установленную копию и выходит
	}

	// config lives next to the executable
	exe, err := os.Executable()
	if err != nil {
		exe = "./samogon"
	}
	cfgPath = filepath.Join(filepath.Dir(exe), "config.json")

	mux := http.NewServeMux()
	mux.HandleFunc("/", serveUI)
	mux.HandleFunc("GET /api/ping", hPing)
	mux.HandleFunc("GET /api/config", hGetConfig)
	mux.HandleFunc("POST /api/config", hSetConfig)
	mux.HandleFunc("GET /api/status", hStatus)
	mux.HandleFunc("POST /api/pick-folder", hPickFolder)
	mux.HandleFunc("POST /api/scan", hScan)
	mux.HandleFunc("POST /api/launch", hLaunch)
	mux.HandleFunc("POST /api/stop", hStop)
	mux.HandleFunc("GET /api/system", hSystem)
	mux.HandleFunc("POST /api/install", hInstall)
	mux.HandleFunc("GET /api/runtimes", hRuntimes)
	mux.HandleFunc("POST /api/runtimes/install", hRuntimeInstall)

	// pick a free port if the default is taken
	listener, err := net.Listen("tcp", *addr)
	if err != nil {
		host, port, _ := net.SplitHostPort(*addr)
		var p int
		fmt.Sscanf(port, "%d", &p)
		for i := 1; i <= 20 && err != nil; i++ {
			listener, err = net.Listen("tcp", fmt.Sprintf("%s:%d", host, p+i))
			if err == nil {
				p += i
			}
		}
		if err != nil {
			log.Fatalf("не удалось занять порт: %v", err)
		}
	}
	realAddr := listener.Addr().String()
	url := "http://" + realAddr

	fmt.Println()
	fmt.Println("  ███████╗ █████╗  ██████╗ ███╗   ██╗ ██████╗ ██╗   ██╗ ██████╗██╗  ██╗")
	fmt.Println("  ██╔════╝██╔══██╗██╔═══██╗████╗  ██║██╔═══██╗██║   ██║██╔════╝██║ ██╔╝")
	fmt.Println("  ███████╗███████║██║   ██║██╔██╗ ██║██║   ██║██║   ██║██║     █████╔╝ ")
	fmt.Println("  ╚════██║██╔══██║██║   ██║██║╚██╗██║██║   ██║██║   ██║██║     ██╔═██╗ ")
	fmt.Println("  ███████║██║  ██║╚██████╔╝██║ ╚████║╚██████╔╝╚██████╔╝╚██████╗██║  ██╗")
	fmt.Println("  ╚══════╝╚═╝  ╚═╝ ╚═════╝ ╚═╝  ╚═══╝ ╚═════╝  ╚═════╝  ╚═════╝╚═╝  ╚═╝")
	fmt.Println("       О Т   Б А Т И   ·   v" + appVersion + "   ·   оконная перегонка")
	fmt.Println()
	fmt.Println("  Ядро слушает:", url)
	fmt.Println("  Конфиг:", cfgPath)
	fmt.Println("  Закрой это окно — лаунчер выключится.")
	fmt.Println()

	srv := &http.Server{Handler: mux, ReadHeaderTimeout: 5 * time.Second}
	serveErr := make(chan error, 1)
	go func() { serveErr <- srv.Serve(listener) }()

	go func() {
		ch := make(chan os.Signal, 1)
		signal.Notify(ch, os.Interrupt, syscall.SIGTERM)
		<-ch
		fmt.Println("\n  ЛАУНЧЕР ЗАКРЫТ. Если игра была запущена — она продолжает работать.")
		os.Exit(0)
	}()

	// ждём, пока ядро реально начнёт отвечать, и только потом открываем окно
	if waitReady(realAddr, 40) {
		fmt.Println("  Ядро готово к работе ✓")
		fmt.Println()
	} else {
		fmt.Println("  ⚠ Ядро не отвечает — открываю окно без проверки")
	}

	if runtime.GOOS == "windows" && !*noBrowser {
		if runNativeWindow(url) {
			// окно закрыто — лаунчер выключается; запущенная игра продолжает работать
			os.Exit(0)
		}
		log.Println("WebView2 недоступен — открываю интерфейс в браузере")
		openURL(url)
	}

	if err := <-serveErr; err != nil {
		log.Println("сервер остановлен:", err)
	}
}

// waitReady дожидается, пока TCP-порт ядра начнёт принимать соединения.
func waitReady(addr string, tries int) bool {
	host, port, err := net.SplitHostPort(addr)
	if err == nil && (host == "" || host == "0.0.0.0" || host == "::") {
		addr = net.JoinHostPort("127.0.0.1", port)
	}
	for i := 0; i < tries; i++ {
		c, err := net.DialTimeout("tcp", addr, 200*time.Millisecond)
		if err == nil {
			c.Close()
			return true
		}
		time.Sleep(100 * time.Millisecond)
	}
	return false
}

/* ---------------- UI ---------------- */

func serveUI(w http.ResponseWriter, r *http.Request) {
	if r.URL.Path == "/" {
		data, err := assets.ReadFile("index.html")
		if err != nil {
			http.Error(w, "ui missing", 500)
			return
		}
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Cache-Control", "no-store")
		w.Write(data)
		return
	}
	if r.URL.Path == "/cover.jpg" {
		data, err := assets.ReadFile("cover.jpg")
		if err != nil {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "image/jpeg")
		w.Header().Set("Cache-Control", "no-store")
		w.Write(data)
		return
	}
	if strings.HasPrefix(r.URL.Path, "/api/") {
		http.NotFound(w, r)
		return
	}
	http.NotFound(w, r)
}

/* ---------------- API ---------------- */

func hPing(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, map[string]any{"app": "samogon-ot-bati", "version": appVersion, "core": true})
}

func hSystem(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, map[string]any{
		"os": runtime.GOOS, "arch": runtime.GOARCH,
		"cpus": runtime.NumCPU(), "gover": runtime.Version(),
	})
}

func hGetConfig(w http.ResponseWriter, r *http.Request) {
	cfg := loadConfig()
	writeJSON(w, cfg)
}

func hSetConfig(w http.ResponseWriter, r *http.Request) {
	var cfg Config
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20)).Decode(&cfg); err != nil {
		writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	data, _ := json.MarshalIndent(cfg, "", "  ")
	if err := os.WriteFile(cfgPath, data, 0o644); err != nil {
		writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	writeJSON(w, map[string]any{"ok": true})
}

func loadConfig() Config {
	var cfg Config
	data, err := os.ReadFile(cfgPath)
	if err != nil {
		return cfg
	}
	json.Unmarshal(data, &cfg)
	return cfg
}

func hStatus(w http.ResponseWriter, r *http.Request) {
	stateMu.Lock()
	running := curCmd != nil && curCmd.Process != nil && curPid != 0
	pid := curPid
	exe := curExe
	code := lastExit
	had := lastExitOK
	stateMu.Unlock()
	resp := map[string]any{"running": running, "pid": pid, "exe": exe}
	if !running && had {
		resp["exitCode"] = code
	}
	writeJSON(w, resp)
}

func hPickFolder(w http.ResponseWriter, r *http.Request) {
	if runtime.GOOS != "windows" {
		writeJSON(w, map[string]any{"error": "нативный выбор папки доступен только в Windows-сборке"})
		return
	}
	ps := `Add-Type -AssemblyName System.Windows.Forms;
$d = New-Object System.Windows.Forms.FolderBrowserDialog;
$d.Description = "Выберите папку с игрой (Xbox Series сборка)";
if ($d.ShowDialog() -eq 'OK') { $d.SelectedPath }`
	out, err := exec.Command("powershell", "-NoProfile", "-STA", "-Command", ps).Output()
	if err != nil {
		writeJSON(w, map[string]any{"error": "диалог отменён или недоступен"})
		return
	}
	path := strings.TrimSpace(string(out))
	if path == "" {
		writeJSON(w, map[string]any{"error": "папка не выбрана"})
		return
	}
	writeJSON(w, map[string]any{"path": path})
}

func hScan(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Dir string `json:"dir"`
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20)).Decode(&req); err != nil {
		writeJSON(w, map[string]any{"error": err.Error()})
		return
	}
	req.Dir = cleanDir(req.Dir)
	list, err := listExes(req.Dir)
	if err != nil {
		writeJSON(w, map[string]any{"error": err.Error()})
		return
	}
	writeJSON(w, map[string]any{"exes": list})
}

func hLaunch(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Dir string `json:"dir"`
		Exe string `json:"exe"`
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20)).Decode(&req); err != nil {
		writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	req.Dir = cleanDir(req.Dir)
	if req.Dir == "" {
		writeJSON(w, map[string]any{"ok": false, "error": "папка с игрой не указана"})
		return
	}
	info, err := os.Stat(req.Dir)
	if err != nil || !info.IsDir() {
		writeJSON(w, map[string]any{"ok": false, "error": "папка не найдена: " + req.Dir})
		return
	}

	target, err := pickExe(req.Dir, req.Exe)
	if err != nil {
		writeJSON(w, map[string]any{"ok": false, "error": err.Error()})
		return
	}

	stateMu.Lock()
	if curCmd != nil && curCmd.Process != nil {
		stateMu.Unlock()
		writeJSON(w, map[string]any{"ok": false, "error": "игра уже запущена"})
		return
	}
	cmd := exec.Command(target)
	cmd.Dir = filepath.Dir(target)
	cmd.SysProcAttr = detachedAttr()
	cmd.Stdout, cmd.Stderr = nil, nil
	if err := cmd.Start(); err != nil {
		stateMu.Unlock()
		writeJSON(w, map[string]any{"ok": false, "error": "не удалось запустить: " + err.Error()})
		return
	}
	curCmd = cmd
	curPid = cmd.Process.Pid
	curExe = filepath.Base(target)
	lastExitOK = false
	pid := curPid
	stateMu.Unlock()

	go func() {
		err := cmd.Wait()
		code := 0
		if err != nil {
			if ee, ok := err.(*exec.ExitError); ok {
				code = ee.ExitCode()
			} else {
				code = -1
			}
		}
		stateMu.Lock()
		if curCmd == cmd {
			curCmd, curPid = nil, 0
		}
		lastExit, lastExitOK = code, true
		stateMu.Unlock()
		log.Printf("процесс завершён: %s (код %d)", filepath.Base(target), code)
	}()

	log.Printf("запущен: %s (pid %d)", target, pid)
	writeJSON(w, map[string]any{"ok": true, "pid": pid, "exe": filepath.Base(target)})
}

func hStop(w http.ResponseWriter, r *http.Request) {
	if stopGame() {
		writeJSON(w, map[string]any{"ok": true, "stopped": true})
		return
	}
	writeJSON(w, map[string]any{"ok": true, "stopped": false})
}

func stopGame() bool {
	stateMu.Lock()
	defer stateMu.Unlock()
	if curCmd == nil || curCmd.Process == nil {
		return false
	}
	err := curCmd.Process.Kill()
	if err == nil {
		log.Println("процесс остановлен, pid", curPid)
	}
	curCmd, curPid = nil, 0
	return err == nil
}

/* ---------------- helpers ---------------- */

func cleanDir(d string) string {
	d = strings.TrimSpace(d)
	d = strings.Trim(d, `"'`)
	return d
}

func listExes(dir string) ([]exeInfo, error) {
	entries, err := os.ReadDir(dir)
	if err != nil {
		return nil, fmt.Errorf("не удалось прочитать папку: %v", err)
	}
	var out []exeInfo
	for _, e := range entries {
		if e.IsDir() || !strings.EqualFold(filepath.Ext(e.Name()), ".exe") {
			continue
		}
		if skipExe(e.Name()) {
			continue
		}
		size := int64(0)
		if info, err := e.Info(); err == nil {
			size = info.Size()
		}
		out = append(out, exeInfo{Name: e.Name(), Size: size})
	}
	sortBySizeDesc(out)
	return out, nil
}

func skipExe(name string) bool {
	low := strings.ToLower(name)
	for _, bad := range []string{
		"uninstall", "setup", "installer", "vcredist", "vc_redist",
		"dxsetup", "crashreporter", "launcher", "update", "patcher",
	} {
		if strings.Contains(low, bad) {
			return true
		}
	}
	return false
}

func sortBySizeDesc(list []exeInfo) {
	for i := 1; i < len(list); i++ {
		for j := i; j > 0 && list[j].Size > list[j-1].Size; j-- {
			list[j], list[j-1] = list[j-1], list[j]
		}
	}
}

// pickExe prefers well-known names, then the biggest executable in the folder.
func pickExe(dir, want string) (string, error) {
	if want != "" {
		p := filepath.Join(dir, want)
		if _, err := os.Stat(p); err == nil {
			return p, nil
		}
	}
	list, err := listExes(dir)
	if err != nil {
		return "", err
	}
	if len(list) == 0 {
		return "", fmt.Errorf("в папке нет подходящих .exe файлов (нужна ваша копия игры)")
	}
	priority := []string{"vodka.exe", "samogon.exe", "gta6.exe", "gtavi.exe", "gta-vi.exe", "game.exe"}
	for _, p := range priority {
		for _, e := range list {
			if strings.EqualFold(e.Name, p) {
				return filepath.Join(dir, e.Name), nil
			}
		}
	}
	return filepath.Join(dir, list[0].Name), nil
}

func writeJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	json.NewEncoder(w).Encode(v)
}
