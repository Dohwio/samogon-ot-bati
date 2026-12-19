// ПОХМЕЛЬЕ · игра — реализация
#include "game.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "core.hpp"
#include "runtimes.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#else
#include <signal.h>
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
    FILETIME c{}, e{}, k{}, u{};
    if (GetProcessTimes(hp, &c, &e, &k, &u)) {
        ULARGE_INTEGER cr, now;
        cr.LowPart = c.dwLowDateTime;
        cr.HighPart = c.dwHighDateTime;
        GetSystemTimeAsFileTime((FILETIME*)&now);
        if (now.QuadPart > cr.QuadPart) h.ageMs = int64_t((now.QuadPart - cr.QuadPart) / 10000);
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
    h.hasWindow = s.real;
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

bool launch(std::string* err) {
    Config c = cfgLoad();
    if (c.gameDir.empty()) {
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
#ifdef _WIN32
    std::wstring wcmd;
    std::wstring wdir;
    if (!runner.empty()) {
        // CLI как у VODKA: <runner> run "<exe>" --execute --console series-s
        wcmd = L"\"" + wideFromUtf8(runner) + L"\" run \"" + wideFromUtf8(target) +
               L"\" --execute --console series-s";
        wdir = wideFromUtf8(pathToStr(strToPath(runner).parent_path()));
        // env слоя — наши рантаймы (VODKA просит выставить руками, у нас автоматом)
        auto setP = [](const wchar_t* k, const std::string& p) {
            if (!p.empty() && dirExists(p)) SetEnvironmentVariableW(k, wideFromUtf8(p).c_str());
        };
        setP(L"LARP_DLSS_PATH", runtimesRoot() + "/dlss");
        setP(L"LARP_STREAMLINE_DIR", runtimesRoot() + "/streamline");
        setP(L"LARP_FSR_PATH", runtimesRoot() + "/fsr");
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
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (hOut != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nullptr;
        si.hStdOutput = hOut;
        si.hStdError = hOut;
    }
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE,
                             DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, wdir.c_str(),
                             &si, &pi);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut); // ребёнок унаследовал свою копию
    if (!ok) {
        if (err)
            *err = "CreateProcess failed (" + std::to_string(GetLastError()) + ") для " +
                   (runner.empty() ? target : runner);
        return false;
    }
    CloseHandle(pi.hThread);
    SetPriorityClass(pi.hProcess, HIGH_PRIORITY_CLASS); // кадры не дёргаются из-за фона
#else
    std::string cwd = runner.empty() ? c.gameDir : pathToStr(strToPath(runner).parent_path());
    g_runnerMode = !runner.empty();
    pid_t child = fork();
    if (child == 0) {
        if (chdir(cwd.c_str()) != 0) _exit(127);
        std::string outLog = instanceDir() + "/launch.log";
        mkDir(instanceDir());
        if (freopen(outLog.c_str(), "w", stdout)) dup2(fileno(stdout), fileno(stderr));
        auto setP = [](const char* k, const std::string& p) {
            if (!p.empty() && dirExists(p)) setenv(k, p.c_str(), 0);
        };
        setP("LARP_DLSS_PATH", runtimesRoot() + "/dlss");
        setP("LARP_STREAMLINE_DIR", runtimesRoot() + "/streamline");
        setP("LARP_FSR_PATH", runtimesRoot() + "/fsr");
        if (!runner.empty())
            execl(runner.c_str(), runner.c_str(), "run", target.c_str(), "--execute", "--console",
                  "series-s", (char*)nullptr);
        else
            execl(target.c_str(), target.c_str(), (char*)nullptr);
        _exit(127);
    }
    if (child < 0) {
        if (err) *err = "fork failed";
        return false;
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

} // namespace sg::game
