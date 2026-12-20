// ПОХМЕЛЬЕ · игра — реализация
#include "game.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <cpuid.h>
#else
#include <cpuid.h>
#endif

#include "core.hpp"
#include "runtimes.hpp"
#include "sett.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <tlhelp32.h>
#else
#include <signal.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace sg::game {

namespace {

std::mutex g_mu;
#ifdef _WIN32
HANDLE g_proc = nullptr;
#else
pid_t g_proc = -1;
#endif
std::thread g_watch;
std::atomic<bool> g_running{false};
std::atomic<bool> g_owned{false}; // мы запускали (можем дать код выхода)
std::atomic<int64_t> g_pid{0};
std::atomic<bool> g_runnerMode{false}; // запуск через слой — stdout/stderr в launch.log

// хвост файла (для диагностики падений раннера/игры)
std::string tailFile(const std::string& p, size_t maxBytes) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return "";
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    long take = sz > (long)maxBytes ? (long)maxBytes : sz;
    std::fseek(f, sz - take, SEEK_SET);
    std::string s((size_t)take, '\0');
    size_t rd = fread(&s[0], 1, (size_t)take, f);
    std::fclose(f);
    s.resize(rd);
    if (sz > take) { // обрезаем первую неполную строку
        auto nl = s.find('\n');
        if (nl != std::string::npos) s = s.substr(nl + 1);
    }
    return s;
}
std::atomic<int64_t> g_lastExit{0};
std::atomic<bool> g_hadExit{false};
std::string g_exe;

std::string baseName(const std::string& p) {
    auto s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

int64_t currentPid() {
#ifdef _WIN32
    return int64_t(GetCurrentProcessId());
#else
    return int64_t(getpid());
#endif
}

// есть ли процесс с таким именем exe
bool findProcessByName(const std::string& exeName, int64_t* pidOut) {
    std::string low = toLower(exeName);
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (toLower(utf8FromWide(pe.szExeFile)) == low) {
                if (pe.th32ProcessID != currentPid()) {
                    if (pidOut) *pidOut = int64_t(pe.th32ProcessID);
                    found = true;
                    break;
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
#else
    std::error_code ec;
    for (auto& e : fs::directory_iterator("/proc", ec)) {
        std::string name = pathToStr(e.path().filename());
        if (!all_of(name.begin(), name.end(), ::isdigit)) continue;
        std::string comm;
        if (!readFileText("/proc/" + name + "/comm", &comm, nullptr)) continue;
        comm = trim(comm);
        if (toLower(comm) == low || toLower(comm + ".exe") == low) {
            int64_t pid = 0;
            try { pid = std::stoll(name); } catch (...) { continue; }
            if (pid != currentPid()) {
                if (pidOut) *pidOut = pid;
                return true;
            }
        }
    }
    return false;
#endif
}

bool processAlive(int64_t pid) { return pidAlive(pid); }

void watchLoop(
#ifdef _WIN32
    HANDLE h
#else
    pid_t child
#endif
) {
#ifdef _WIN32
    WaitForSingleObject(h, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    std::lock_guard<std::mutex> lk(g_mu);
    CloseHandle(h);
    g_lastExit = int64_t(int32_t(code)); // NTSTATUS может быть > INT32_MAX — знаковое приведение
    g_hadExit = true;
#else
    int status = 0;
    waitpid(child, &status, 0);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    std::lock_guard<std::mutex> lk(g_mu);
    g_lastExit = code;
    g_hadExit = true;
#endif
    // упало — показываем хвост консоли запуска (почему не работает — видно в журнале)
    if (g_runnerMode.load() && g_lastExit.load() != 0) {
        std::string t = tailFile(instanceDir() + "/launch.log", 900);
        if (!t.empty()) {
            logLine(LogLevel::Warn, "консоль запуска (хвост launch.log):");
            std::istringstream ss(t);
            std::string ln;
            int shown = 0;
            while (shown < 5 && std::getline(ss, ln)) {
                if (!ln.empty()) {
                    logLine(LogLevel::Warn, "  " + ln);
                    shown++;
                }
            }
        }
    }
    g_running = false;
    g_owned = false;
    g_pid = 0;
}

} // namespace

std::string pickExe(const std::string& dir, const std::string& want, std::string* err) {
    if (dir.empty()) {
        if (err) *err = "папка с игрой не указана";
        return "";
    }
    if (!dirExists(dir)) {
        if (err) *err = "папка не найдена: " + dir;
        return "";
    }
    if (!want.empty()) {
        std::string p = dir + "/" + want;
        if (fileExists(p)) return p;
    }
    std::vector<std::string> exes;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(strToPath(dir), ec)) {
        if (!e.is_regular_file()) continue;
        std::string n = pathToStr(e.path().filename());
        if (n.size() > 4 && toLower(n.substr(n.size() - 4)) == ".exe") exes.push_back(n);
    }
    if (exes.empty()) {
        if (err) *err = "в папке нет .exe (нужна ваша копия игры)";
        return "";
    }
    const char* prio[] = {"vodka.exe", "samogon.exe", "gta6.exe", "gtavi.exe", "gta-vi.exe",
                          "game.exe"};
    for (auto* p : prio)
        for (auto& e : exes)
            if (iequals(e, p)) return dir + "/" + e;
    return dir + "/" + exes[0];
}

// окно и возраст процесса (для state() и health-check)
void procWindowAge(int64_t pid, bool* win, int64_t* age) {
    *win = false;
    *age = -1;
#ifdef _WIN32
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!hp) return;
    FILETIME c{}, e{}, k{}, u{};
    if (GetProcessTimes(hp, &c, &e, &k, &u)) {
        ULARGE_INTEGER cr, now;
        cr.LowPart = c.dwLowDateTime;
        cr.HighPart = c.dwHighDateTime;
        GetSystemTimeAsFileTime((FILETIME*)&now);
        if (now.QuadPart > cr.QuadPart) *age = int64_t((now.QuadPart - cr.QuadPart) / 10000);
    }
    CloseHandle(hp);
    struct Scan {
        DWORD pid;
        bool real;
    } s{(DWORD)pid, false};
    EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            auto* sc = (Scan*)lp;
            DWORD p = 0;
            GetWindowThreadProcessId(w, &p);
            if (p != sc->pid || !IsWindowVisible(w)) return TRUE;
            wchar_t cls[64] = L"";
            GetClassNameW(w, cls, 64);
            if (wcscmp(cls, L"#32770") != 0) { // не диалог ошибок
                sc->real = true;
                return FALSE;
            }
            return TRUE;
        },
        (LPARAM)&s);
    *win = s.real;
#else
    *win = true; // на linux проверку окна не делаем
#endif
}

State state() {
    State s;
    std::lock_guard<std::mutex> lk(g_mu);
    bool alive = false;
    int64_t pid = g_pid.load();
    if (g_running.load()) {
        if (g_owned.load()) alive = true;
        else alive = processAlive(pid); // приаттачены к чужому процессу
        if (!alive && g_running.exchange(false)) {
            g_pid = 0;
            g_hadExit = false; // код неизвестен — мы его не ждали
        }
    }
    s.running = alive;
    s.pid = alive ? pid : 0;
    s.lastExit = g_lastExit.load();
    s.hadExit = g_hadExit.load();
    s.exe = g_exe;
    if (alive) procWindowAge(pid, &s.hasWindow, &s.ageMs);
    return s;
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_running.load()) return;
    int64_t pid = g_pid.load();
#ifdef _WIN32
    auto killTree = [](int64_t p) {
        if (p <= 0) return;
        std::string cmd = "taskkill /PID " + std::to_string(p) + " /T /F";
        STARTUPINFOW siw{};
        PROCESS_INFORMATION pi{};
        std::wstring wcmd = wideFromUtf8(cmd);
        if (CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &siw, &pi)) {
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    };
    if (g_owned.load() && g_proc) {
        TerminateProcess(g_proc, 0); // watchLoop закроет хэндл и вычистит состояние (код 0)
        // раннер мог держать игру отдельным процессом — добиваем дерево по имени exe
        int64_t gp = 0;
        if (!g_exe.empty() && findProcessByName(g_exe, &gp) && gp != pid) killTree(gp);
    } else if (pid > 0) {
        killTree(pid);
        g_running = false;
        g_pid = 0;
    }
#else
    if (pid > 0) kill(pid_t(pid), SIGTERM);
#endif
}

// ---------- игровые библиотеки (Xbox-стек ларп/VODKA) ----------
namespace {
const char* kGameDlls[] = {"xmem.dll",   "d3d12_xs.dll", "xg_xs.dll", "XCRDAPI.dll",
                           "chad.dll",   "xapu.dll",     "AcpHal.dll", nullptr};

void searchDlls(const fs::path& dir, int depth, const std::set<std::string>& want,
                std::map<std::string, fs::path>& found, const fs::path& skip) {
    if (depth < 0 || found.size() == want.size() || dir.empty()) return;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (found.size() == want.size()) return;
        if (e.is_regular_file(ec)) {
            std::string low = toLower(pathToStr(e.path().filename()));
            if (want.count(low) && !found.count(low)) found[low] = e.path();
        }
    }
    if (depth == 0) return;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (found.size() == want.size()) return;
        if (!e.is_directory(ec)) continue;
        if (!skip.empty() && e.path().lexically_normal() == skip) continue; // не ныряем в саму папку exe
        searchDlls(e.path(), depth - 1, want, found, skip);
    }
}
} // namespace

std::vector<std::string> missingGameDlls(const std::string& dir) {
    std::vector<std::string> miss;
    if (dir.empty()) return miss;
    for (const char** p = kGameDlls; *p; ++p)
        if (!fileExists(dir + "/" + *p)) miss.push_back(*p);
    return miss;
}

int fetchGameDlls(const std::string& dir, std::vector<std::string>* copied, std::string* err) {
    if (copied) copied->clear();
    auto miss = missingGameDlls(dir);
    if (miss.empty()) {
        if (err) err->clear();
        return 0;
    }
    std::set<std::string> want;
    for (auto& m : miss) want.insert(toLower(m));
    std::map<std::string, fs::path> found;
    fs::path skip = strToPath(dir).lexically_normal();
    fs::path root = skip.parent_path();
    for (int up = 0; up < 4 && !root.empty() && found.size() < want.size(); up++) {
        searchDlls(root, 3, want, found, skip);
        if (root.parent_path() == root) break;
        root = root.parent_path();
    }
    int n = 0;
    std::string left;
    for (auto& m : miss) {
        auto it = found.find(toLower(m));
        if (it == found.end()) {
            if (!left.empty()) left += ", ";
            left += m;
            continue;
        }
        std::string src = pathToStr(it->second);
        std::string dstName = pathToStr(it->second.filename()); // оригинальный регистр
        std::string cerr;
        if (copyFileTo(src, dir + "/" + dstName, &cerr)) {
            if (copied) copied->push_back(dstName);
            n++;
        } else {
            if (!left.empty()) left += ", ";
            left += m;
        }
    }
    if (err) *err = left; // что так и не нашлось
    return n;
}

// ---------- раннер-слой (VODKA = форк larp; victory в пакете — та же семья) ----------
std::string resolveRunner(const std::string& gameDir, const std::string& explicitPath) {
    if (!explicitPath.empty() && fileExists(explicitPath)) return explicitPath;
    //2) свой слой (ставится лаунчером в runtimes/runner) — самостоятельный путь
    std::string ours = runtimesRoot() + "/runner/vodka.exe";
    if (fileExists(ours)) return ours;
    if (gameDir.empty()) return "";
    std::error_code ec;
    fs::path pkg = strToPath(gameDir).lexically_normal().parent_path();
    //3) пакет: <pkg>/Launcher/*.exe — victory-3d-rtx-pareto-residency.exe
    if (!pkg.empty() && dirExists(pathToStr(pkg))) {
        for (auto& e : fs::directory_iterator(pkg, ec)) {
            if (!e.is_directory(ec)) continue;
            if (!iequals(pathToStr(e.path().filename()), "launcher")) continue;
            std::string best;
            for (auto& f : fs::directory_iterator(e.path(), ec)) {
                if (!f.is_regular_file(ec)) continue;
                std::string n = pathToStr(f.path().filename());
                if (n.size() < 5 || toLower(n.substr(n.size() - 4)) != ".exe") continue;
                if (toLower(n).find("victory") != std::string::npos) return pathToStr(f.path());
                if (best.empty()) best = pathToStr(f.path());
            }
            if (!best.empty()) return best;
        }
    }
    //4) установленный vodka.exe: рядом с игрой и в штатных местах установки
    std::vector<std::string> cands;
    if (!pkg.empty()) {
        cands.push_back(pathToStr(pkg / "vodka.exe"));
        cands.push_back(pathToStr(pkg / "VODKA" / "vodka.exe"));
    }
    cands.push_back(gameDir + "/vodka.exe");
#ifdef _WIN32
    const wchar_t* la = _wgetenv(L"LOCALAPPDATA");
    if (la) {
        std::string root = utf8FromWide(la);
        cands.push_back(root + "/Programs/VODKA/vodka.exe");
        cands.push_back(root + "/VODKA/vodka.exe");
    }
    cands.push_back("C:/Program Files/VODKA/vodka.exe");
    cands.push_back("C:/VODKA/vodka.exe");
#endif
    for (auto& c : cands)
        if (fileExists(c)) return c;
    return "";
}

std::string runnerLabel(const std::string& runner) {
    if (runner.empty()) return "напрямую (exe)";
    std::string low = toLower(pathToStr(strToPath(runner).filename()));
    if (low.find("vodka") != std::string::npos) return "VODKA";
    if (low.find("victory") != std::string::npos) return "Victory (пакет)";
    return pathToStr(strToPath(runner).filename());
}

// убить дерево процессов (Windows: taskkill /T /F)
void killTreePid(int64_t p) {
#ifdef _WIN32
    if (p <= 0) return;
    std::string cmd = "taskkill /PID " + std::to_string(p) + " /T /F";
    STARTUPINFOW siw{};
    PROCESS_INFORMATION pi{};
    std::wstring wcmd = wideFromUtf8(cmd);
    if (CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       nullptr, &siw, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
#else
    if (p > 0) kill(pid_t(p), SIGTERM);
#endif
}

// здоровье уже запущенного процесса: наш ли путь, есть ли НАСТОЯЩЕЕ окно (не диалог
// ошибок), возраст. Нужно, чтобы не «подхватывать» зомби от прошлых попыток.
struct ProcHealth {
    bool ours = false;
    bool hasWindow = false;
    int64_t ageMs = -1;
};
ProcHealth inspectProc(int64_t pid, const std::string& target, const std::string& runner) {
    ProcHealth h;
#ifdef _WIN32
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!hp) {
        h.ours = true; // нет доступа — доверяем (как раньше)
        return h;
    }
    wchar_t buf[MAX_PATH];
    DWORD n = MAX_PATH;
    std::string ppath;
    if (QueryFullProcessImageNameW(hp, 0, buf, &n)) ppath = utf8FromWide(buf);
    h.ours = ppath.empty() || iequals(ppath, target) ||
             (!runner.empty() && iequals(ppath, runner));
    CloseHandle(hp);
    procWindowAge(pid, &h.hasWindow, &h.ageMs);
#else
    (void)target;
    (void)runner;
    h.ours = true;
    h.hasWindow = true; // на linux проверку окна не делаем — аттач как раньше
#endif
    return h;
}

// показать/на передний план окно чужого процесса (при подхвате юзер должен его УВИДЕТЬ)
void revealWindow(int64_t pid) {
#ifdef _WIN32
    struct S {
        DWORD pid;
        HWND found;
    } s{(DWORD)pid, nullptr};
    EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            auto* sc = (S*)lp;
            DWORD p = 0;
            GetWindowThreadProcessId(w, &p);
            if (p != sc->pid || !IsWindowVisible(w)) return TRUE;
            wchar_t cls[64] = L"";
            GetClassNameW(w, cls, 64);
            if (wcscmp(cls, L"#32770") == 0) return TRUE;
            sc->found = w;
            return FALSE;
        },
        (LPARAM)&s);
    if (s.found) {
        ShowWindow(s.found, IsIconic(s.found) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(s.found);
    }
#else
    (void)pid;
#endif
}

// ================= графика: наши q*-настройки -> переменные LARP_* =================
// ground truth (исходники VODKA): env выигрывает у settings.ini, значения — из
// crates/larp-game/src/settings.rs. Пустое значение = не ставить (оставить как в игре).
namespace {
std::string sGet(const nlohmann::json& S, const char* k) {
    if (!S.is_object() || !S.contains(k)) return "";
    const auto& v = S[k];
    try {
        if (v.is_string()) return v.get<std::string>();
        if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
        if (v.is_number()) {
            double d = v.get<double>();
            if (d == double(int64_t(d))) return std::to_string(int64_t(d));
            return std::to_string(d);
        }
    } catch (...) {
    }
    return "";
}
void envPut(std::vector<std::pair<std::string, std::string>>& out, const char* k,
            const std::string& v) {
    if (!v.empty()) out.push_back({k, v});
}
} // namespace

std::vector<std::pair<std::string, std::string>> larpEnv(const Config& c) {
    std::vector<std::pair<std::string, std::string>> out;
    nlohmann::json S = nlohmann::json::object();
    try {
        if (c.extra.contains("settings") && c.extra["settings"].is_object())
            S = c.extra["settings"];
    } catch (...) {
    }

    // апскейлер: «DLSS 5 · Качество» -> LARP_UPSCALER=dlss LARP_UPSCALER_SCALE=quality
    std::string up = sGet(S, "qUpscale");
    if (!up.empty()) {
        std::string scaler, mode;
        if (up.find("DLSS") != std::string::npos) {
            scaler = "dlss";
            if (up.find("Баланс") != std::string::npos) mode = "balanced";
            else if (up.find("Производ") != std::string::npos) mode = "performance";
            else mode = "ultra quality";
        } else if (up.find("FSR") != std::string::npos) {
            scaler = "fsr";
            mode = "ultra quality";
        } else if (up.find("XeSS") != std::string::npos) {
            scaler = "xess";
            mode = "ultra quality";
        } else if (up.find("Нативн") != std::string::npos) {
            scaler = "off"; // настоящее нативное разрешение
        }
        envPut(out, "LARP_UPSCALER", scaler);
        if (!mode.empty()) envPut(out, "LARP_UPSCALER_SCALE", mode);
    }

    // MFG: qFgMul «Выкл»/2x/3x/4x (× из старого формата нормализуем)
    std::string fg = sGet(S, "qFgMul");
    if (fg == "2×") fg = "2x";
    if (fg == "3×") fg = "3x";
    if (fg == "4×") fg = "4x";
    if (fg == "Выкл" || fg == "off" || fg == "0") {
        envPut(out, "LARP_FRAME_GENERATION", "off");
    } else if (fg == "2x" || fg == "3x" || fg == "4x") {
        envPut(out, "LARP_FRAME_GENERATION", fg);
        envPut(out, "LARP_FRAME_GENERATOR", "dlss"); // MFG-unlocker: DLSS-FG на RTX 20/30/40
    }

    // разрешение вывода qRes (0=1080p, 0.7=1440p, 1.6=4K — из UI-подписей)
    std::string res = sGet(S, "qRes");
    if (res == "0") envPut(out, "LARP_RESOLUTION", "1920x1080");
    else if (res == "0.7") envPut(out, "LARP_RESOLUTION", "2560x1440");
    else if (res == "1.6") envPut(out, "LARP_RESOLUTION", "3840x2160");

    // лимит FPS qCap: валидные значения слоя 20/30/40/60/120; прочее — не ставим
    std::string cap = sGet(S, "qCap");
    if (cap == "20" || cap == "30" || cap == "40" || cap == "60" || cap == "120")
        envPut(out, "LARP_FRAME_RATE", cap);

    // окно qDisplay
    std::string dm = sGet(S, "qDisplay");
    if (dm == "Оконное" || dm == "windowed") envPut(out, "LARP_DISPLAY_MODE", "windowed");
    else if (dm == "Без окна" || dm == "borderless")
        envPut(out, "LARP_DISPLAY_MODE", "borderless");

    // HDR qHdr
    std::string hd = sGet(S, "qHdr");
    if (hd == "Вкл" || hd == "on") envPut(out, "LARP_HDR", "on");
    else if (hd == "Выкл" || hd == "off") envPut(out, "LARP_HDR", "off");

    // NVIDIA Reflex qReflex
    std::string rf = sGet(S, "qReflex");
    if (rf == "On" || rf == "on") envPut(out, "LARP_REFLEX", "on");
    else if (rf == "Boost" || rf == "boost") envPut(out, "LARP_REFLEX", "boost");
    else if (rf == "Выкл" || rf == "off") envPut(out, "LARP_REFLEX", "off");

    // текстуры qTex
    std::string tx = sGet(S, "qTex");
    if (tx == "Полные" || tx == "full") envPut(out, "LARP_TEXTURE_DETAIL", "full");
    else if (tx == "−1 уровень" || tx == "1 level down")
        envPut(out, "LARP_TEXTURE_DETAIL", "1 level down");
    else if (tx == "−2 уровня" || tx == "2 levels down")
        envPut(out, "LARP_TEXTURE_DETAIL", "2 levels down");

    // полный каталог VODKA: значения v.* (Settings-экран) перекрывают q*-маппинг;
    // env-ключи ставим всегда, когда ключ задан (ground truth: crates/larp-game)
    for (const auto& d : sett::catalog()) {
        if (!d.env) continue; // ini-only -> settings.ini, не env
        std::string val = sett::get(S, d.key);
        if (val.empty()) continue;
        bool replaced = false;
        for (auto& [k, v] : out)
            if (k == d.env) {
                v = val;
                replaced = true;
                break;
            }
        if (!replaced) out.push_back({d.env, val});
    }

    return out;
}

std::string larpEnvSummary(const Config& c) {
    auto evs = larpEnv(c);
    if (evs.empty()) return "как в игре (без переопределений)";
    std::string out;
    for (size_t i = 0; i < evs.size(); i++) {
        std::string k = evs[i].first;
        if (k.rfind("LARP_", 0) == 0) k = k.substr(5);
        if (i) out += " · ";
        out += k + "=" + evs[i].second;
    }
    return out;
}

// авто-поиск папки игры: корни дисков, один уровень вглубь, только известные exe игры
std::string autoFindGameDir() {
#ifdef _WIN32
    const char* gameExes[] = {"game_scarlett_master.exe", "gta6.exe", "gtavi.exe", "gta-vi.exe",
                              "game_scarlett.exe"};
    wchar_t buf[512];
    DWORD n = GetLogicalDriveStringsW(511, buf);
    if (!n || n >= 512) return "";
    std::string skip[2] = {exeDir(), dataRoot()};
    for (wchar_t* d = buf; *d; d += wcslen(d) + 1) {
        std::string root = utf8FromWide(d);
        std::error_code ec;
        for (auto& e : fs::directory_iterator(strToPath(root), ec)) {
            if (!e.is_directory(ec)) continue;
            std::string p = pathToStr(e.path());
            std::string low = toLower(p);
            if (low.find("\\windows") != std::string::npos) continue;
            if (!skip[0].empty() && low.find(toLower(skip[0])) != std::string::npos) continue;
            if (!skip[1].empty() && low.find(toLower(skip[1])) != std::string::npos) continue;
            for (auto* g : gameExes)
                if (fileExists(p + "/" + g)) return p;
        }
    }
    return "";
#else
    return "";
#endif
}

// видеопамять в МБ: DXGI адаптеры (только аппаратные)
int detectVramMb() {
#ifdef _WIN32
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)) || !f) return 0;
    int best = 0;
    for (UINT i = 0;; i++) {
        IDXGIAdapter1* a = nullptr;
        if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        if (a) {
            DXGI_ADAPTER_DESC1 d{};
            if (a->GetDesc1(&d) == S_OK && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                int mb = int(d.DedicatedVideoMemory >> 20);
                if (mb > best) best = mb;
            }
            a->Release();
        }
    }
    f->Release();
    return best;
#else
    return 0;
#endif
}

// ================= ПРЕФЛАЙТ / ОТЧЁТ: запуск с нуля =================
namespace {
std::string nowStr() {
    char b[32];
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &tmv);
    return b;
}
int64_t freeSpaceGb(const std::string& dir) {
    std::error_code ec;
    auto si = fs::space(strToPath(dir.empty() ? exeDir() : dir), ec);
    if (ec) return -1;
    return int64_t(si.available / (1024ULL * 1024 * 1024));
}
} // namespace

bool cpuAvx2() {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx)) return false;
    if (!(ecx & (1u << 27)) || !(ecx & (1u << 28))) return false; // OSXSAVE + AVX
    if (!__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx)) return false;
    return (ebx & (1u << 5)) != 0; // AVX2
#else
    return true; // не-x86 — слой тут не запускаем, чек пропускаем
#endif
}

std::vector<GpuInfo> listGpus() {
    std::vector<GpuInfo> out;
#ifdef _WIN32
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)) || !f) return out;
    for (UINT i = 0;; i++) {
        IDXGIAdapter1* a = nullptr;
        if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        if (a) {
            DXGI_ADAPTER_DESC1 d{};
            if (a->GetDesc1(&d) == S_OK && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                GpuInfo g;
                g.name = utf8FromWide(d.Description);
                g.vramMb = int(d.DedicatedVideoMemory >> 20);
                g.vendor = int(d.VendorId);
                ID3D12Device* dev = nullptr;
                g.d3d12 = SUCCEEDED(
                    D3D12CreateDevice(a, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), (void**)&dev));
                if (dev) dev->Release();
                out.push_back(g);
            }
            a->Release();
        }
    }
    f->Release();
#endif
    return out;
}

Preflight preflight(const Config& c) {
    Preflight pf;
    auto add = [&](const char* id, const char* title, Check::St st, const std::string& detail,
                   bool fixable = false) {
        Check k;
        k.id = id;
        k.title = title;
        k.st = st;
        k.detail = detail;
        k.fixable = fixable;
        pf.checks.push_back(k);
    };

    // 1) папка
    if (c.gameDir.empty())
        add("folder", "папка", Check::Err, "не указана — выбери папку с игрой");
    else if (!dirExists(c.gameDir))
        add("folder", "папка", Check::Err, "не найдена: " + c.gameDir, false);
    else
        add("folder", "папка", Check::Ok, c.gameDir);

    // 2) exe
    std::string perr;
    std::string target = pickExe(c.gameDir, c.exe, &perr);
    if (target.empty())
        add("exe", "exe", Check::Err, perr.empty() ? "exe игры не найден" : perr);
    else {
        int64_t sz = fileSize(target);
        if (sz >= 0 && sz < 512 * 1024)
            add("exe", "exe", Check::Warn,
                pathToStr(strToPath(target).filename()) + " подозрительно маленький (" +
                    std::to_string(sz / 1024) + " КБ)");
        else
            add("exe", "exe", Check::Ok, pathToStr(strToPath(target).filename()));
    }

    // 3) dll игры (xmem, d3d12_xs, ...) — чинится из папки пакета
    std::string exeDirG = target.empty() ? c.gameDir : pathToStr(strToPath(target).parent_path());
    auto miss = target.empty() ? std::vector<std::string>{} : missingGameDlls(exeDirG);
    if (target.empty())
        add("dll", "dll игры", Check::Warn, "проверим после выбора exe");
    else if (!miss.empty()) {
        std::string d = "нет " + std::to_string(miss.size()) + ": " + miss[0];
        if (miss.size() > 1) d += " …";
        add("dll", "dll игры", Check::Err, d + " — авто-ремонт найдёт в пакете", true);
    } else
        add("dll", "dll игры", Check::Ok, "все на месте");

    // 4) слой
    std::string rEx;
    try {
        if (c.extra.contains("settings") && c.extra["settings"].is_object() &&
            c.extra["settings"].contains("runner") &&
            c.extra["settings"]["runner"].is_string())
            rEx = c.extra["settings"]["runner"].get<std::string>();
    } catch (...) {
    }
    std::string runner = resolveRunner(c.gameDir, rEx);
    if (!runner.empty())
        add("runner", "слой", Check::Ok, runnerLabel(runner));
    else if (rt::installed("runner", nullptr, nullptr))
        add("runner", "слой", Check::Ok, "свой VODKA в рантаймах");
    else
        add("runner", "слой", Check::Warn, "скачается при запуске (25 МБ)");

    // 5) железо: AVX2 (жёстко), GPU (DXGI)
    if (!cpuAvx2())
        add("hw", "процессор", Check::Err,
            "нет AVX2 — слой VODKA не запустить (нужен x86-64-v3)");
    else
        add("hw", "процессор", Check::Ok, "AVX2 есть");
    auto gpus = listGpus();
    if (gpus.empty()) {
        add("gpu", "видеокарта", Check::Warn, "не определена (DXGI)");
    } else {
        GpuInfo& g = gpus[0];
        std::string who = g.name + " " + std::to_string(g.vramMb / 1024) + " ГБ";
        if (!g.d3d12)
            add("gpu", "видеокарта", Check::Err, who + " — нет D3D12 level12.0");
        else if (g.vendor == 0x10DE)
            add("gpu", "видеокарта", Check::Ok, who + " · D3D12 ок");
        else
            add("gpu", "видеокарта", Check::Warn,
                who + " — слой официально заточен под NVIDIA RTX");
    }

    // 6) диск
    int64_t gb = freeSpaceGb(c.gameDir);
    if (gb < 0)
        add("disk", "диск", Check::Warn, "место не проверить");
    else if (gb < 15)
        add("disk", "диск", Check::Err, "мало места: " + std::to_string(gb) + " ГБ (нужно ≥15)");
    else
        add("disk", "диск", Check::Ok, std::to_string(gb) + " ГБ свободно");

    // 7) данные/локи
    if (!dirExists(instanceDir())) {
        std::string e;
        bool ok = mkDir(instanceDir()) && fileExists(dataRoot() + "/.lock");
        add("data", "данные", ok ? Check::Ok : Check::Err,
            ok ? instanceDir() : "каталог данных не создаётся: " + instanceDir(), !ok);
    } else
        add("data", "данные", Check::Ok, instanceDir());

    pf.ready = true;
    for (auto& k : pf.checks)
        if (k.st == Check::Err) pf.ready = false;
    return pf;
}

bool autoRepair(std::string* msg) {
    std::string out;
    Config c = cfgLoad();
    std::string perr;
    std::string target = pickExe(c.gameDir, c.exe, &perr);
    if (!target.empty()) {
        std::string exeDirG = pathToStr(strToPath(target).parent_path());
        auto miss = missingGameDlls(exeDirG);
        if (!miss.empty()) {
            std::vector<std::string> copied;
            std::string ferr;
            int n = fetchGameDlls(exeDirG, &copied, &ferr);
            if (n > 0) out += "dll скопировано из пакета: " + std::to_string(n);
            auto still = missingGameDlls(exeDirG);
            if (!still.empty()) {
                if (msg)
                    *msg = (out.empty() ? "" : out + "; ") + "не нашлось: " + still[0] +
                           " — положи рядом с exe";
                return false;
            }
            if (out.empty()) out = "dll в порядке";
        } else if (out.empty())
            out = "dll в порядке";
    }
    if (!dirExists(instanceDir())) mkDir(instanceDir());
    if (!fileExists(dataRoot() + "/.lock")) mkDir(dataRoot());
    if (msg) *msg = out.empty() ? "ремонт не требуется" : out;
    logLine(LogLevel::Ok, "авто-ремонт: " + (msg ? *msg : out));
    return true;
}

std::string systemReport(const Config& c) {
    std::string r;
    r += "ПОХМЕЛЬЕ — отчёт о системе\n";
    r += "дата: " + nowStr() + "\n\n";
    r += "[железо]\n";
    r += "AVX2: " + std::string(cpuAvx2() ? "есть" : "НЕТ — слой не запустить") + "\n";
    auto gpus = listGpus();
    if (gpus.empty()) r += "GPU: не определён (DXGI)\n";
    for (auto& g : gpus) {
        const char* v = g.vendor == 0x10DE ? "NVIDIA"
                        : g.vendor == 0x1002 ? "AMD"
                        : g.vendor == 0x8086 ? "Intel"
                                             : "другой";
        r += "GPU: " + g.name + " · " + std::to_string(g.vramMb / 1024) + " ГБ · " + v +
             " · D3D12 " + (g.d3d12 ? "ок" : "НЕТ") + "\n";
    }
    r += "\n[игровые файлы]\n";
    std::string perr;
    std::string target = pickExe(c.gameDir, c.exe, &perr);
    r += "папка: " + (c.gameDir.empty() ? "(не указана)" : c.gameDir) + "\n";
    r += "exe: " + (target.empty() ? ("НЕ НАЙДЕН (" + perr + ")")
                                   : target + " (" + std::to_string(fileSize(target) / (1024 * 1024)) +
                                         " МБ)") +
            "\n";
    if (!target.empty()) {
        auto miss = missingGameDlls(pathToStr(strToPath(target).parent_path()));
        if (miss.empty()) r += "dll: все на месте\n";
        else {
            r += "dll: не хватает " + std::to_string(miss.size()) + " —";
            for (auto& m : miss) r += " " + m;
            r += "\n";
        }
    }
    r += "диск свободно: " + std::to_string(freeSpaceGb(c.gameDir)) + " ГБ\n";
    r += "слой: " + (resolveRunner(c.gameDir, "").empty() ? "не найден (скачается)" : resolveRunner(c.gameDir, "")) +
            "\n";

    r += "\n[префлайт]\n";
    for (auto& k : preflight(c).checks)
        r += std::string(k.st == Check::Ok ? "OK   " : k.st == Check::Warn ? "WARN " : "ERR  ") +
             k.title + ": " + k.detail + "\n";

    r += "\n[конфиг]\n" + configPath() + "\n";
    try {
        if (c.extra.contains("settings") && c.extra["settings"].is_object())
            r += c.extra["settings"].dump(2) + "\n";
    } catch (...) {
    }
    auto evs = larpEnv(c);
    if (!evs.empty()) {
        r += "\n[LARP_* при следующем запуске]\n";
        for (auto& [k, v] : evs) r += k + "=" + v + "\n";
    }

    r += "\n[хвост launch.log]\n";
    std::string ll;
    if (readFileText(instanceDir() + "/launch.log", &ll, nullptr)) {
        if (ll.size() > 4000) ll = "…" + ll.substr(ll.size() - 4000);
        r += ll;
    } else
        r += "(пусто — свежий запуск ещё не делался)\n";
    r += "\n[журнал лаунчера]\n";
    for (auto& [lv, msg] : logTail(20))
        r += msg + "\n";
    return r;
}

bool launch(std::string* err) {
    Config c = cfgLoad();
    // лог — с САМОГО первого шага: он больше никогда не будет пустым
    std::string outLogTop = instanceDir() + "/launch.log";
    mkDir(instanceDir());
    {
        std::ofstream lf(outLogTop, std::ios::trunc);
        lf << "[launch] " << nowStr() << "\n"
           << "[launch] gameDir=" << c.gameDir << "\n"
           << "[launch] exe=" << c.exe << "\n"
           << "[launch] gpu=" << (listGpus().empty() ? "?" : listGpus()[0].name) << "\n"
           << "[launch] avx2=" << (cpuAvx2() ? "yes" : "NO") << "\n";
    }
    if (c.gameDir.empty()) {
        logLine(LogLevel::Err, "запуск: папка с игрой не указана");
        if (err) *err = "папка с игрой не указана";
        return false;
    }
    std::string target = pickExe(c.gameDir, c.exe, err);
    if (target.empty()) return false;

    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_running.load()) {
            int64_t p = g_pid.load();
            if (g_owned.load() || processAlive(p)) {
                if (err) *err = "игра уже запущена";
                return false;
            }
            g_running = false;
        }
    }

    // 0) раннер-слой «как в водке»: victory из пакета / vodka.exe ("" — напрямую)
    std::string runnerPath;
    try {
        if (c.extra.contains("settings") && c.extra["settings"].is_object() &&
            c.extra["settings"].contains("runner") && c.extra["settings"]["runner"].is_string())
            runnerPath = c.extra["settings"]["runner"].get<std::string>();
    } catch (...) {
    }
    std::string runner = resolveRunner(c.gameDir, runnerPath);

    // 1) конфиг для игры: рядом с exe (рабочая папка) + наш master в instance/
    nlohmann::json j;
    j["gameDir"] = c.gameDir;
    j["exe"] = pathToStr(strToPath(target).filename());
    j["extra"] = c.extra;
    std::string jtxt = j.dump(2);
    std::string werr;
    if (!writeFileText(c.gameDir + "/config.json", jtxt, &werr))
        logLine(LogLevel::Warn, "конфиг в папку игры не записался: " + werr);
    if (!cfgSave(c, nullptr)) logLine(LogLevel::Warn, "master-конфиг не записался");

    // 2) рантаймы в папку игры (dlss/mfg и пр.)
    if (!c.extra.contains("settings") || !c.extra["settings"].contains("copyRt") ||
        c.extra["settings"]["copyRt"].get<bool>()) {
        std::string msg;
        int n = rt::copyToGameDir(c.gameDir, &msg);
        if (n > 0) logLine(LogLevel::Info, msg);
    }

    // 3) уже запущен? Сначала проверяем здоровье: путь наш, есть настоящее окно,
    //    возраст. Зомби от прошлых попыток (нет окна, старый) — убиваем и идём дальше.
    std::string exeName = pathToStr(strToPath(target).filename());
    int64_t otherPid = 0;
    bool att = findProcessByName(exeName, &otherPid);
    if (!att && !runner.empty())
        att = findProcessByName(pathToStr(strToPath(runner).filename()), &otherPid);
    if (att) {
        ProcHealth h = inspectProc(otherPid, target, runner);
        bool zombie = h.ours && !h.hasWindow && h.ageMs > 20000; // старше20с и окна нет
        if (h.ours && !zombie) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_running = true;
            g_owned = false;
            g_pid = otherPid;
            g_exe = exeName;
            g_hadExit = false;
            // диагностика в launch.log — при подхвате лог больше НИКОГДА не пустой
            {
                std::ofstream lf(instanceDir() + "/launch.log", std::ios::app);
                lf << "[attach] pid=" << otherPid << " window=" << (h.hasWindow ? "yes" : "no")
                   << " age_ms=" << h.ageMs << " exe=" << exeName << "\n";
            }
            revealWindow(otherPid); // юзер ДОЛЖЕН увидеть окно — покажу/выведу вперёд
#ifdef _WIN32
            if (HANDLE hp = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                        (DWORD)otherPid)) {
                std::thread([hp]() { watchLoop(hp); }).detach(); // код выхода — в журнале
            }
#endif
            logLine(LogLevel::Ok, exeName + " уже запущен (pid " + std::to_string(otherPid) +
                                      (h.hasWindow ? ") — подхватил: окно есть, показал"
                                                   : ") — подхватил: процесс молодой, окно ещё нет"));
            return true;
        }
        if (zombie) {
            logLine(LogLevel::Warn, "зомби: pid " + std::to_string(otherPid) +
                                        " живёт " + std::to_string(h.ageMs / 1000) +
                                        "с без окна — убиваю и запускаю заново");
            killTreePid(otherPid);
        } else if (!h.ours) {
            logLine(LogLevel::Warn,
                    "другая копия игры (" + std::to_string(otherPid) +
                        ") — не трогаю, запускаю свою");
        }
        // идём дальше — свежий запуск
    }

    // 3б) запуск напрямую — Xbox-dll обязаны быть рядом с exe (раннер их не требует)
    if (runner.empty()) {
        std::string exeDir = pathToStr(strToPath(target).parent_path());
        auto miss = missingGameDlls(exeDir);
        if (!miss.empty()) {
            std::vector<std::string> got;
            std::string ferr;
            int n = fetchGameDlls(exeDir, &got, &ferr);
            if (n > 0) {
                std::string j;
                for (auto& gn : got) j += (j.empty() ? "" : ", ") + gn;
                logLine(LogLevel::Ok, "подтянул dll из пакета: " + j);
            }
            miss = missingGameDlls(exeDir);
            if (!miss.empty()) {
                std::string j;
                for (auto& m : miss) j += (j.empty() ? "" : ", ") + m;
                if (err)
                    *err = "нет dll: " + j + " — положи их рядом с exe (папка пакета игры)";
                return false;
            }
        }
    }

    // 4) запуск
    // завершаем наблюдение за прошлым процессом ДО захвата мьютекса (иначе join под локом — deadlock)
    if (g_watch.joinable()) g_watch.join();
    auto larpEvs = larpEnv(c); // наши q*-настройки -> LARP_* (иначе настройки мертвы)
    if (!larpEvs.empty())
        logLine(LogLevel::Info, "графика → игра: " + larpEnvSummary(c));

    // --- как у VODKA перед стартом: settings.ini в наш data-dir + авто-бэкап сейвов ---
    {
        nlohmann::json S = nlohmann::json::object();
        try {
            if (c.extra.contains("settings") && c.extra["settings"].is_object())
                S = c.extra["settings"];
        } catch (...) {
        }
        std::string ierr;
        if (!sett::iniWrite(instanceDir(), S, &ierr))
            logLine(LogLevel::Warn, "settings.ini: " + ierr);
        std::string berr;
        if (sett::backupCreate(instanceDir(), "launch", &berr))
            logLine(LogLevel::Info, "сейвы: авто-бэкап перед запуском");
        else if (!berr.empty() && berr.find("сейвов нет") == std::string::npos)
            logLine(LogLevel::Warn, "бэкап сейвов: " + berr);
    }

    // консоль пресета по VRAM (VODKA recommended_preset): <11 ГБ -> series-s, иначе series-x
    std::string cons = "series-s";
    {
        auto gs = listGpus();
        double gb = gs.empty() ? 8.0 : gs[0].vramMb / 1024.0;
        cons = sett::recommendedPreset(gb).console;
    }
#ifdef _WIN32
    std::wstring wcmd;
    std::wstring wdir;
    // графика из конфига -> env (наследуется CreateProcess; и для раннера, и напрямую)
    for (auto& [k, v] : larpEvs)
        SetEnvironmentVariableW(wideFromUtf8(k).c_str(), wideFromUtf8(v).c_str());
    if (!runner.empty()) {
        // CLI как у VODKA: <runner> run "<exe>" --execute --console series-s
        wcmd = L"\"" + wideFromUtf8(runner) + L"\" run \"" + wideFromUtf8(target) +
               L"\" --execute --console " + wideFromUtf8(cons);
        wdir = wideFromUtf8(pathToStr(strToPath(runner).parent_path()));
        // env слоя — наши рантаймы (VODKA просит выставить руками, у нас автоматом)
        auto setP = [](const wchar_t* k, const std::string& p) {
            if (!p.empty() && dirExists(p)) SetEnvironmentVariableW(k, wideFromUtf8(p).c_str());
        };
        setP(L"LARP_DLSS_PATH", runtimesRoot() + "/dlss");
        setP(L"LARP_STREAMLINE_DIR", runtimesRoot() + "/streamline");
        setP(L"LARP_FSR_PATH", runtimesRoot() + "/fsr");
        // data-dir слоя: settings.ini и сейвы живут в нашем instance (VODKA-раскладка)
        mkDir(instanceDir());
        SetEnvironmentVariableW(L"LARP_DATA_DIR", wideFromUtf8(instanceDir()).c_str());
        std::string mfg = runtimesRoot() + "/mfg/MFGUnlocker.dll";
        if (fileExists(mfg))
            SetEnvironmentVariableW(L"LARP_MFG_UNLOCKER", wideFromUtf8(mfg).c_str());
        logLine(LogLevel::Info, "раннер: " + runner + " (" + runnerLabel(runner) + ")");
    } else {
        wcmd = L"\"" + wideFromUtf8(target) + L"\"";
        wdir = wideFromUtf8(c.gameDir);
    }
    logLine(LogLevel::Info, "команда: " + utf8FromWide(wcmd.c_str()));
    g_runnerMode = !runner.empty();
    // stdout/stderr запуска → instance/launch.log (иначе «не работает» — вслепую)
    std::string outLog = instanceDir() + "/launch.log";
    mkDir(instanceDir());
    HANDLE hOut = CreateFileW(wideFromUtf8(outLog).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut != INVALID_HANDLE_VALUE) SetFilePointer(hOut, 0, nullptr, FILE_END); // дописываем к заголовку
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (hOut != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nullptr;
        si.hStdOutput = hOut;
        si.hStdError = hOut;
        if (!larpEvs.empty()) { // что именно применено — видно в логе запуска
            std::string el;
            for (auto& [k, v] : larpEvs) el += "[env] " + k + "=" + v + "\n";
            DWORD wr = 0;
            WriteFile(hOut, el.data(), (DWORD)el.size(), &wr, nullptr);
        }
    }
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE,
                             DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, wdir.c_str(),
                             &si, &pi);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut); // ребёнок унаследовал свою копию
    if (!ok) {
        DWORD le = GetLastError();
        logLine(LogLevel::Err, "CreateProcess failed: " + std::to_string(le));
        if (err)
            *err = "CreateProcess failed (" + std::to_string(le) + ") для " +
                   (runner.empty() ? target : runner);
        return false;
    }
    CloseHandle(pi.hThread);
    SetPriorityClass(pi.hProcess, HIGH_PRIORITY_CLASS); // кадры не дёргаются из-за фона
    // контроль старта: мгновенные падения (нет dll, крэш инициализации) ловим сразу
    bool died = WaitForSingleObject(pi.hProcess, 1500) == WAIT_OBJECT_0;
    DWORD code = 0;
    if (died) GetExitCodeProcess(pi.hProcess, &code);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_pid = int64_t(pi.dwProcessId);
        g_exe = exeName;
        g_owned = true;
        g_hadExit = died;
        g_lastExit = int64_t(int32_t(code));
        g_running = !died;
        if (!died)
            g_watch = std::thread(watchLoop, pi.hProcess); // код выхода — в журнале
        else
            CloseHandle(pi.hProcess);
    }
    if (died) {
        std::string dec = decodeExit(int64_t(int32_t(code)));
        std::ofstream lf(outLog, std::ios::app);
        lf << "[stage] process died code=" << code << "\n";
        logLine(LogLevel::Err, "процесс умер сразу, код " + std::to_string(code) +
                                   (dec.empty() ? "" : (" — " + dec)) + " (см. launch.log)");
        if (err)
            *err = "процесс умер сразу, код " + std::to_string(code) +
                   (dec.empty() ? "" : (" — " + dec)) + " · причина в launch.log";
        return false;
    }
    logLine(LogLevel::Ok, "процесс жив, pid " + std::to_string(pi.dwProcessId));
#else
    std::string cwd = runner.empty() ? c.gameDir : pathToStr(strToPath(runner).parent_path());
    g_runnerMode = !runner.empty();
    pid_t child = fork();
    if (child == 0) {
        if (chdir(cwd.c_str()) != 0) _exit(127);
        std::string outLog = instanceDir() + "/launch.log";
        mkDir(instanceDir());
        if (freopen(outLog.c_str(), "a", stdout)) dup2(fileno(stdout), fileno(stderr));
        auto setP = [](const char* k, const std::string& p) {
            if (!p.empty() && dirExists(p)) setenv(k, p.c_str(), 0);
        };
        setP("LARP_DLSS_PATH", runtimesRoot() + "/dlss");
        setP("LARP_STREAMLINE_DIR", runtimesRoot() + "/streamline");
        setP("LARP_FSR_PATH", runtimesRoot() + "/fsr");
        setenv("LARP_DATA_DIR", instanceDir().c_str(), 0);
        for (auto& [k, v] : larpEvs) setenv(k.c_str(), v.c_str(), 0);
        if (!larpEvs.empty()) {
            std::string el;
            for (auto& [k, v] : larpEvs) el += "[env] " + k + "=" + v + "\n";
            fputs(el.c_str(), stdout);
        }
        if (!runner.empty())
            execl(runner.c_str(), runner.c_str(), "run", target.c_str(), "--execute", "--console",
                  cons.c_str(), (char*)nullptr);
        else
            execl(target.c_str(), target.c_str(), (char*)nullptr);
        _exit(127);
    }
    if (child < 0) {
        if (err) *err = "fork failed";
        return false;
    }
    // контроль старта: мгновенные падения ловим за1.5 с ДО запуска watch-потока
    {
        int st = 0;
        bool died = false;
        for (int i = 0; i < 15 && !died; i++) {
            usleep(100000);
            pid_t r = waitpid(child, &st, WNOHANG);
            if (r == child) died = true;
        }
        if (died) {
            int code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
            std::ofstream lf(instanceDir() + "/launch.log", std::ios::app);
            lf << "[stage] process died code=" << code << "\n";
            logLine(LogLevel::Err, "процесс умер сразу, код " + std::to_string(code) +
                                       " (см. launch.log)");
            if (err)
                *err = "процесс умер сразу, код " + std::to_string(code) +
                       " · причина в launch.log";
            return false;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_proc = child;
        g_running = true;
        g_owned = true;
        g_pid = int64_t(child);
        g_exe = exeName;
        g_hadExit = false;
        g_watch = std::thread(watchLoop, child);
    }
    logLine(LogLevel::Ok, "процесс жив, pid " + std::to_string(child));
#endif
    logLine(LogLevel::Ok, "запущен: " + (runner.empty() ? target : runner));
    return true;
}

// ================= сейвы VODKA =================

namespace {
void countFiles(const std::string& root, int* n, int cap = 5000) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(strToPath(root), ec);
         it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_regular_file()) {
            if (++(*n) >= cap) return;
        }
    }
}

std::string documentsDir() {
#ifdef _WIN32
    const wchar_t* up = _wgetenv(L"USERPROFILE");
    if (up) {
        std::string d = utf8FromWide(up) + "/Documents";
        if (dirExists(d)) return d;
    }
    return "";
#else
    const char* h = getenv("HOME");
    std::string d = std::string(h ? h : "/tmp") + "/Documents";
    return dirExists(d) ? d : "";
#endif
}

std::string sanitize(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.') o.push_back(c);
        else o.push_back('_');
    }
    return o.empty() ? "save" : o;
}
} // namespace

std::vector<SaveSrc> scanSaves(const std::string& gameDir) {
    std::vector<SaveSrc> out;
    std::vector<std::string> roots = {localAppData()};
    std::string docs = documentsDir();
    if (!docs.empty()) roots.push_back(docs);
    if (!gameDir.empty()) roots.push_back(gameDir);

    auto consider = [&](const std::string& dirPath) {
        std::string low = toLower(dirPath);
        bool interesting = low.find("vodka") != std::string::npos ||
                           low.find("skuza") != std::string::npos ||
                           low.find("gta") != std::string::npos ||
                           low.find("dohwio") != std::string::npos;
        if (!interesting) return;
        for (auto& s : out)
            if (s.path == dirPath) return;
        int n = 0;
        countFiles(dirPath, &n);
        if (n == 0) return;
        SaveSrc s;
        s.path = dirPath;
        s.label = pathToStr(strToPath(dirPath).filename());
        s.files = n;
        out.push_back(s);
    };

    for (auto& root : roots) {
        std::error_code ec;
        if (!dirExists(root)) continue;
        // уровень1: app.* и *vodka* и т.п.
        for (auto& e : fs::directory_iterator(strToPath(root), ec)) {
            if (!e.is_directory()) continue;
            consider(pathToStr(e.path()));
            // уровень2: внутри кандидата — saves/profiles
            std::string sub = pathToStr(e.path());
            std::error_code ec2;
            for (auto& e2 : fs::directory_iterator(strToPath(sub), ec2)) {
                if (!e2.is_directory()) continue;
                std::string n2 = toLower(pathToStr(e2.path().filename()));
                if (n2 == "saves" || n2 == "profiles" || n2 == "savegames")
                    consider(pathToStr(e2.path()));
            }
        }
    }
    return out;
}

bool importSave(const SaveSrc& src, std::string* err) {
    if (!dirExists(src.path)) {
        if (err) *err = "папка не найдена: " + src.path;
        return false;
    }
    std::string dest = instanceDir() + "/saves/" + sanitize(src.label);
    std::error_code ec;
    fs::create_directories(strToPath(dest), ec);
    // копируем дерево
    int n = 0;
    for (auto it = fs::recursive_directory_iterator(strToPath(src.path), ec);
         it != fs::recursive_directory_iterator(); ++it) {
        auto rel = fs::relative(it->path(), strToPath(src.path), ec);
        if (ec) continue;
        fs::path target = strToPath(dest) / rel;
        if (it->is_directory()) {
            fs::create_directories(target, ec);
        } else if (it->is_regular_file()) {
            fs::create_directories(target.parent_path(), ec);
            fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
            if (!ec) n++;
        }
    }
    if (n == 0) {
        if (err) *err = "не удалось скопировать файлы";
        return false;
    }
    writeFileText(dest + "/.origin.txt", src.path, nullptr);
    logLine(LogLevel::Ok, "импорт сейвов: " + std::to_string(n) + " файлов из " + src.path);
    return true;
}

std::vector<std::string> importedList() {
    std::vector<std::string> v;
    std::string root = instanceDir() + "/saves";
    std::error_code ec;
    if (!dirExists(root)) return v;
    for (auto& e : fs::directory_iterator(strToPath(root), ec))
        if (e.is_directory()) v.push_back(pathToStr(e.path().filename()));
    std::sort(v.begin(), v.end());
    return v;
}

bool restoreToGame(std::string* err) {
    std::string root = instanceDir() + "/saves";
    std::error_code ec;
    if (!dirExists(root)) {
        if (err) *err = "нет импортированных сейвов";
        return false;
    }
    int total = 0;
    for (auto& e : fs::directory_iterator(strToPath(root), ec)) {
        if (!e.is_directory()) continue;
        std::string dir = pathToStr(e.path());
        std::string origin;
        readFileText(dir + "/.origin.txt", &origin, nullptr);
        origin = trim(origin);
        if (origin.empty()) origin = cfgLoad().gameDir;
        if (origin.empty()) continue;
        mkDir(origin);
        for (auto& f : fs::recursive_directory_iterator(strToPath(dir), ec)) {
            if (!f.is_regular_file()) continue;
            std::string nm = pathToStr(f.path().filename());
            if (nm == ".origin.txt") continue;
            auto rel = fs::relative(f.path(), strToPath(dir), ec);
            if (ec) continue;
            fs::path target = strToPath(origin) / rel;
            fs::create_directories(target.parent_path(), ec);
            fs::copy_file(f.path(), target, fs::copy_options::overwrite_existing, ec);
            if (!ec) total++;
        }
    }
    if (total == 0) {
        if (err) *err = "файлов для восстановления не найдено";
        return false;
    }
    logLine(LogLevel::Ok, "сейвы возвращены: " + std::to_string(total) + " файлов");
    return true;
}


// ================= PC Setup: железо и подготовка шейдеров =================
// Портировано с VODKA: launcher hardware.rs (классификатор архитектуры),
// pcsetup.rs (DXR/HAGS/pagefile/GPU-preference), process/preparation.rs.

namespace {

std::string cpuBrand() {
#ifdef _WIN32
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid(0x80000000, &a, &b, &c, &d) && a >= 0x80000004) {
        char brand[49] = {};
        unsigned* p = (unsigned*)brand;
        __get_cpuid(0x80000002, &p[0], &p[1], &p[2], &p[3]);
        __get_cpuid(0x80000003, &p[4], &p[5], &p[6], &p[7]);
        __get_cpuid(0x80000004, &p[8], &p[9], &p[10], &p[11]);
        std::string t = trim(brand);
        if (!t.empty()) return t;
    }
    return "CPU неизвестен";
#else
    std::ifstream f("/proc/cpuinfo");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("model name", 0) == 0) {
            auto p = line.find(':');
            if (p != std::string::npos) return trim(line.substr(p + 1));
        }
    }
    return "CPU неизвестен";
#endif
}

std::string osName() {
#ifdef _WIN32
    typedef LONG(WINAPI * RtlGetVersion_t)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto rv = ntdll ? (RtlGetVersion_t)GetProcAddress(ntdll, "RtlGetVersion") : nullptr;
    OSVERSIONINFOW o{};
    o.dwOSVersionInfoSize = sizeof(o);
    if (rv && rv(&o) == 0)
        return "Windows " + std::to_string(o.dwMajorVersion) + "." + std::to_string(o.dwMinorVersion);
    return "Windows";
#else
    struct utsname u {};
    if (uname(&u) == 0) return std::string(u.sysname) + " " + u.release;
    return "Linux";
#endif
}

} // namespace

std::string archFromName(const std::string& adapter) {
    // порт adapter_family из launcher/src-tauri/src/hardware.rs (VODKA)
    std::string lower = toLower(adapter);
    if (lower.find("rtx") != std::string::npos) {
        std::istringstream ss(lower);
        std::string word;
        while (ss >> word) {
            if (word == "blackwell") return "blackwell";
            if (word == "ada") return "ada";
            if (word == "quadro") return "turing";
        }
    }
    auto rx = lower.find("rx");
    if (rx != std::string::npos) {
        std::string suffix = lower.substr(rx + 2);
        size_t sp = suffix.find_first_not_of(" \t");
        suffix = sp == std::string::npos ? "" : suffix.substr(sp);
        size_t digits = 0;
        while (digits < suffix.size() && isdigit((unsigned char)suffix[digits])) digits++;
        if (digits == 4) {
            char f = suffix[0];
            if (f == '6') return "rdna2";
            if (f == '7') return "rdna3";
            if (f == '9') return "rdna4";
            return "unknown";
        }
    }
    std::string name = lower;
    name.erase(std::remove(name.begin(), name.end(), ' '), name.end());
    struct {
        const char* model;
        const char* arch;
    } table[] = {{"titanrtx", "turing"},   {"rtxa", "ampere"},     {"rtx2050", "ampere"},
                 {"rtx20", "turing"},      {"gtx16", "turing"},    {"rtx30", "ampere"},
                 {"rtx40", "ada"},         {"rtx50", "blackwell"}, {"intel(r)arc", "arc"},
                 {"intelarc", "arc"}};
    for (auto& t : table)
        if (name.find(t.model) != std::string::npos) return t.arch;
    return "unknown";
}

#ifdef _WIN32
namespace {

// D3D12 ray tracing tier первого аппаратного адаптера: -1 ошибка, иначе0/10/11
int probeDxrTier() {
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)) || !f) return -1;
    int tier = -1;
    for (UINT i = 0;; i++) {
        IDXGIAdapter1* a = nullptr;
        if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        if (!a) continue;
        DXGI_ADAPTER_DESC1 d{};
        if (a->GetDesc1(&d) == S_OK && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            ID3D12Device* dev = nullptr;
            if (SUCCEEDED(D3D12CreateDevice(a, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                                            (void**)&dev)) &&
                dev) {
#ifdef D3D12_FEATURE_D3D12_OPTIONS5
                D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5{};
                if (SUCCEEDED(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5,
                                                       sizeof(o5))))
                    tier = int(o5.RaytracingTier); // 0 /10 (1.0) /11 (1.1)
                else
                    tier = -1;
#else
                tier = -1;
#endif
                dev->Release();
            }
            a->Release();
            break; // первый аппаратный адаптер — как в PC Setup
        }
        a->Release();
    }
    f->Release();
    return tier;
}

std::string regSz(HKEY root, const wchar_t* sub, const wchar_t* name, bool* found) {
    if (found) *found = false;
    wchar_t buf[512];
    DWORD sz = sizeof(buf) - sizeof(wchar_t), type = 0;
    LONG r = RegGetValueW(root, sub, name, RRF_RT_REG_SZ, &type, buf, &sz);
    if (r == ERROR_SUCCESS && type == REG_SZ) {
        if (found) *found = true;
        return utf8FromWide(buf);
    }
    return "";
}

int regDword(HKEY root, const wchar_t* sub, const wchar_t* name, bool* found) {
    if (found) *found = false;
    DWORD v = 0, sz = sizeof(v), type = 0;
    LONG r = RegGetValueW(root, sub, name, RRF_RT_REG_DWORD, &type, &v, &sz);
    if (r == ERROR_SUCCESS && (type == REG_DWORD || type == REG_BINARY)) {
        if (found) *found = true;
        return int(v);
    }
    return 0;
}

std::string pagefileText() {
    // PagingFiles: "C:\pagefile.sys 0 0" = системный; пусто/бито = отключён
    wchar_t buf[1024];
    DWORD sz = sizeof(buf) - sizeof(wchar_t), type = 0;
    const wchar_t* sub = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
    LONG r = RegGetValueW(HKEY_LOCAL_MACHINE, sub, L"PagingFiles", RRF_RT_REG_MULTI_SZ, &type, buf,
                          &sz);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    long long totalGb = (long long)(ms.ullTotalPageFile >> 20);
    long long physGb = (long long)(ms.ullTotalPhys >> 20);
    if (r != ERROR_SUCCESS || sz <= sizeof(wchar_t))
        return "файл подкачки не найден (коммит " + std::to_string(totalGb) + " ГБ, ОЗУ " +
               std::to_string(physGb) + " ГБ)";
    std::wstring multi(buf, buf + sz / sizeof(wchar_t));
    std::string first = utf8FromWide(multi.c_str());
    bool managed = first.find(" 0 0") != std::string::npos || first.find(" 0\r") != std::string::npos;
    std::string state = managed ? "системный" : "вручную";
    return first + " (" + state + ", коммит " + std::to_string(totalGb) + " ГБ, ОЗУ " +
           std::to_string(physGb) + " ГБ)";
}

std::string nvidiaDriverText() {
    const wchar_t* cls = L"SYSTEM\\CurrentControlSet\\Control\\Class\\"
                         L"{4d36e968-e325-11ce-bfc1-08002be10318}";
    for (int i = 0; i < 16; i++) {
        wchar_t sub[80];
        swprintf(sub, 80, L"%s\\%04d", cls, i);
        bool f1 = false, f2 = false;
        std::string ver = regSz(HKEY_LOCAL_MACHINE, sub, L"DriverVersion", &f1);
        std::string desc = regSz(HKEY_LOCAL_MACHINE, sub, L"DriverDesc", &f2);
        if (f1 && f2 && !ver.empty()) {
            DWORD vend = 0;
            bool fv = false;
            vend = (DWORD)regDword(HKEY_LOCAL_MACHINE, sub, L"VendorId", &fv);
            if (!fv || vend == 0x10DE || toLower(desc).find("nvidia") != std::string::npos)
                return desc + ": " + ver;
        }
    }
    return "";
}

} // namespace

int queryGpuPreference(const std::string& exePath) {
    if (exePath.empty()) return -1;
    std::wstring key = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
    std::wstring wexe = wideFromUtf8(exePath);
    bool found = false;
    std::string v = regSz(HKEY_CURRENT_USER, key.c_str(), wexe.c_str(), &found);
    if (!found) return -1;
    return v.find("=2") != std::string::npos ? 1 : 0;
}

bool setGpuPreference(const std::string& exePath, bool high, std::string* err) {
    if (exePath.empty()) {
        if (err) *err = "путь к exe не настроен";
        return false;
    }
    std::wstring key = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
    std::wstring wexe = wideFromUtf8(exePath);
    std::wstring val = high ? L"GpuPreference=2;" : L"GpuPreference=1;";
    HKEY h = nullptr;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                             &h, nullptr);
    if (r != ERROR_SUCCESS) {
        if (err) *err = "RegCreateKeyEx " + std::to_string(r);
        return false;
    }
    r = RegSetValueExW(h, wexe.c_str(), 0, REG_SZ, (const BYTE*)val.c_str(),
                       DWORD((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    if (r != ERROR_SUCCESS) {
        if (err) *err = "RegSetValueEx " + std::to_string(r);
        return false;
    }
    return true;
}
#else  // !_WIN32
int queryGpuPreference(const std::string&) { return -1; }
bool setGpuPreference(const std::string&, bool, std::string* err) {
    if (err) *err = "только Windows";
    return false;
}
#endif

HardwareInfo hwInfo() {
    HardwareInfo h;
    auto gpus = listGpus();
    if (!gpus.empty()) {
        h.gpu = gpus[0].name;
        h.vramMb = gpus[0].vramMb;
        h.vendor = gpus[0].vendor;
        h.arch = archFromName(h.gpu);
    }
    h.cpu = cpuBrand();
    h.cores = int(std::thread::hardware_concurrency());
    h.os = osName();
#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) h.ramMb = int(ms.ullTotalPhys >> 20);
    h.dxrTier = probeDxrTier();
    {
        bool f = false;
        int m = regDword(HKEY_LOCAL_MACHINE,
                         L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"HwSchMode", &f);
        h.hags = !f ? -1 : (m == 2 ? 1 : (m == 1 ? 0 : -1));
    }
    h.pagefile = pagefileText();
    h.nvidiaDriver = nvidiaDriverText();
    // GPU-preference для нашего exe
    try {
        Config cc = cfgLoad();
        if (!cc.gameDir.empty() && !cc.exe.empty())
            h.gpuPref = queryGpuPreference(cc.gameDir + "/" + cc.exe);
    } catch (...) {
    }
#else
    long pages = sysconf(_SC_PHYS_PAGES);
    long psize = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && psize > 0) h.ramMb = int((long long)pages * psize >> 20);
    h.pagefile = "swap: " + std::to_string(sysconf(_SC_AVPHYS_PAGES) * sysconf(_SC_PAGE_SIZE) >> 20) +
                 " ГБ свободно";
#endif
    return h;
}

// ---------- подготовка шейдеров (VODKA: --prepare-mode full) ----------
bool prepareShaders(const Config& c, std::string* report, std::string* err) {
    std::string rEx;
    try {
        if (c.extra.contains("settings") && c.extra["settings"].is_object() &&
            c.extra["settings"].contains("runner") && c.extra["settings"]["runner"].is_string())
            rEx = c.extra["settings"]["runner"].get<std::string>();
    } catch (...) {
    }
    std::string runner = resolveRunner(c.gameDir, rEx);
    if (runner.empty()) {
        if (err) *err = "слой не найден — сначала запусти игру или установи рантаймы";
        return false;
    }
    std::string perr;
    std::string target = pickExe(c.gameDir, c.exe, &perr);
    if (target.empty()) {
        if (err) *err = "exe игры не найден: " + perr;
        return false;
    }
    std::string cons = "series-s";
    {
        auto gs = listGpus();
        double gb = gs.empty() ? 8.0 : gs[0].vramMb / 1024.0;
        cons = sett::recommendedPreset(gb).console;
    }
    mkDir(instanceDir());
    const std::string log = instanceDir() + "/shaders.log";
#ifdef _WIN32
    std::wstring wcmd = L"\\\"" + wideFromUtf8(runner) + L"\\\" run \\\"" + wideFromUtf8(target) +
                        L"\\\" --execute --console " + wideFromUtf8(cons) +
                        L" --prepare-mode full";
    std::wstring wdir = wideFromUtf8(pathToStr(strToPath(runner).parent_path()));
    HANDLE hOut = CreateFileW(wideFromUtf8(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (hOut != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hOut;
        si.hStdError = hOut;
    }
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             wdir.c_str(), &si, &pi);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (!ok) {
        if (err) *err = "запуск подготовки не удался (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    // ждём до15 минут
    DWORD wait = WaitForSingleObject(pi.hProcess, 15 * 60 * 1000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    pid_t child = fork();
    if (child == 0) {
        if (chdir(pathToStr(strToPath(runner).parent_path()).c_str()) != 0) _exit(127);
        if (freopen(log.c_str(), "w", stdout)) dup2(fileno(stdout), fileno(stderr));
        execl(runner.c_str(), runner.c_str(), "run", target.c_str(), "--execute", "--console",
              cons.c_str(), "--prepare-mode", "full", (char*)nullptr);
        _exit(127);
    }
    if (child < 0) {
        if (err) *err = "fork failed";
        return false;
    }
    int status = 0;
    int code = -1;
    for (int i = 0; i < 900; i++) {
        pid_t r = waitpid(child, &status, WNOHANG);
        if (r == child) {
            code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            break;
        }
        usleep(1000000);
    }
    if (code == -1) {
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
        if (err) *err = "подготовка не завершилась за15 минут";
        return false;
    }
#endif
    // разбор лога (как preparation.rs у VODKA)
    std::ifstream f(log, std::ios::binary);
    std::string line, tail;
    int prepared = -1, total = -1;
    bool badArgs = false, found = false;
    while (std::getline(f, line)) {
        if (line.size() > 4000) line = line.substr(line.size() - 4000);
        tail = line; // последняя строка для ошибки
        if (line.find("unexpected argument") != std::string::npos ||
            line.find("unrecognized") != std::string::npos ||
            line.find("unknown command") != std::string::npos)
            badArgs = true;
        auto p = line.find("prepared ");
        if (p != std::string::npos) {
            int n = -1, m = -1;
            if (sscanf(line.c_str() + p, "prepared %d/%d", &n, &m) == 2 && m > 0) {
                prepared = n;
                total = m;
                found = true;
            }
        }
    }
#ifdef _WIN32
    // код выхода уже закрыт выше
#else
    (void)code;
#endif
    if (badArgs) {
        if (err) *err = "слой не поддерживает --prepare-mode — обнови рантаймы";
        return false;
    }
    if (!found) {
        if (err)
            *err = "итог подготовки не найден" + (tail.empty() ? "" : (": " + tail));
        return false;
    }
    if (report) *report = std::to_string(prepared) + "/" + std::to_string(total) + " шейдеров";
    logLine(LogLevel::Ok, "подготовка шейдеров: " + *report);
    return true;
}

} // namespace sg::game
