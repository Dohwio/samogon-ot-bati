// ПОХМЕЛЬЕ · ядро — реализация
#include "core.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>

#include <filesystem>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace sg {

// ================================================================= SHA-256

namespace {
struct SHA256Ctx {
    uint64_t bitlen = 0;
    uint32_t state[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                         0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    uint8_t data[64];
    size_t datalen = 0;
};

uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

void sha256Transform(SHA256Ctx& c, const uint8_t* d) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t m[64];
    for (int i = 0; i < 16; i++)
        m[i] = (uint32_t(d[i * 4]) << 24) | (uint32_t(d[i * 4 + 1]) << 16) |
               (uint32_t(d[i * 4 + 2]) << 8) | uint32_t(d[i * 4 + 3]);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(m[i - 15], 7) ^ rotr(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = rotr(m[i - 2], 17) ^ rotr(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }
    uint32_t a = c.state[0], b = c.state[1], cc = c.state[2], d2 = c.state[3];
    uint32_t e = c.state[4], f = c.state[5], g = c.state[6], h = c.state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + k[i] + m[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d2 + t1;
        d2 = cc; cc = b; b = a; a = t1 + t2;
    }
    c.state[0] += a; c.state[1] += b; c.state[2] += cc; c.state[3] += d2;
    c.state[4] += e; c.state[5] += f; c.state[6] += g; c.state[7] += h;
}

void sha256Update(SHA256Ctx& c, const uint8_t* d, size_t len) {
    for (size_t i = 0; i < len; i++) {
        c.data[c.datalen++] = d[i];
        if (c.datalen == 64) {
            sha256Transform(c, c.data);
            c.bitlen += 512;
            c.datalen = 0;
        }
    }
}

std::string sha256Final(SHA256Ctx& c) {
    size_t i = c.datalen;
    c.data[i++] = 0x80;
    if (i > 56) {
        while (i < 64) c.data[i++] = 0;
        sha256Transform(c, c.data);
        i = 0;
    }
    while (i < 56) c.data[i++] = 0;
    c.bitlen += uint64_t(c.datalen) * 8;
    for (int j = 7; j >= 0; j--) c.data[i + j] = uint8_t((c.bitlen >> (8 * (7 - j))) & 0xff);
    // порядок байт длины: big-endian
    uint64_t bl = c.bitlen;
    for (int j = 0; j < 8; j++) c.data[56 + j] = uint8_t((bl >> (56 - 8 * j)) & 0xff);
    sha256Transform(c, c.data);
    char out[65];
    for (int j = 0; j < 8; j++) std::sprintf(out + j * 8, "%08x", c.state[j]);
    return std::string(out, 64);
}
} // namespace

std::string sha256Hex(const std::string& data) {
    SHA256Ctx c;
    sha256Update(c, reinterpret_cast<const uint8_t*>(data.data()), data.size());
    return sha256Final(c);
}

std::string sha256File(const std::string& path, std::string* err) {
    std::ifstream in(strToPath(path), std::ios::binary);
    if (!in) {
        if (err) *err = "не открылся файл: " + path;
        return "";
    }
    SHA256Ctx c;
    char buf[1 << 16];
    while (in) {
        in.read(buf, sizeof(buf));
        auto n = in.gcount();
        if (n > 0) sha256Update(c, reinterpret_cast<const uint8_t*>(buf), size_t(n));
    }
    return sha256Final(c);
}

// ================================================================= пути и файлы

#ifdef _WIN32
std::string utf8FromWide(const wchar_t* w) {
    if (!w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring wideFromUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring w(size_t(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}
#else
std::string utf8FromWide(const wchar_t* w) {
    std::string s;
    if (!w) return s;
    for (const wchar_t* p = w; *p; ++p) {
        unsigned cp = unsigned(*p);
        if (cp < 0x80) s.push_back(char(cp));
        else if (cp < 0x800) {
            s.push_back(char(0xC0 | (cp >> 6)));
            s.push_back(char(0x80 | (cp & 0x3F)));
        } else {
            s.push_back(char(0xE0 | (cp >> 12)));
            s.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            s.push_back(char(0x80 | (cp & 0x3F)));
        }
    }
    return s;
}
std::wstring wideFromUtf8(const std::string& s) {
    std::wstring w;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = 0;
        int len = 1;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) { cp = (c & 0x1F) << 6 | (s[i + 1] & 0x3F); len = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = (c & 0x0F) << 12 | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); len = 3;
        } else { cp = '?'; }
        w.push_back(wchar_t(cp));
        i += size_t(len);
    }
    return w;
}
#endif

fs::path strToPath(const std::string& s) {
#ifdef _WIN32
    return fs::path(wideFromUtf8(s));
#else
    return fs::path(s);
#endif
}
std::string pathToStr(const fs::path& p) {
#ifdef _WIN32
    return utf8FromWide(p.c_str());
#else
    return p.string();
#endif
}

std::string exeDir() {
#ifdef _WIN32
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    if (n == 0 || n >= 32768) return ".";
    return pathToStr(fs::path(buf).parent_path());
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = 0;
    return pathToStr(fs::path(buf).parent_path());
#endif
}

std::string localAppData() {
#ifdef _WIN32
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 32768);
    if (n > 0 && n < 32768) return utf8FromWide(buf);
    const wchar_t* home = _wgetenv(L"USERPROFILE");
    if (home) return utf8FromWide(home) + "\\AppData\\Local";
    return ".";
#else
    const char* h = getenv("HOME");
    return std::string(h ? h : "/tmp") + "/.local/share";
#endif
}

std::string dataRoot() { return localAppData() + "/app.dohwio.samogon"; }
std::string instanceDir() { return dataRoot() + "/instance"; }
std::string runtimesRoot() { return exeDir() + "/runtimes"; }
std::string configPath() { return instanceDir() + "/config.json"; }

bool mkDir(const std::string& p) {
    std::error_code ec;
    fs::create_directories(strToPath(p), ec);
    return dirExists(p);
}
bool fileExists(const std::string& p) {
    std::error_code ec;
    return fs::is_regular_file(strToPath(p), ec);
}
bool dirExists(const std::string& p) {
    std::error_code ec;
    return fs::is_directory(strToPath(p), ec);
}
int64_t fileSize(const std::string& p) {
    std::error_code ec;
    auto sz = fs::file_size(strToPath(p), ec);
    return ec ? -1 : int64_t(sz);
}
bool copyFileTo(const std::string& src, const std::string& dst, std::string* err) {
    std::error_code ec;
    fs::copy_file(strToPath(src), strToPath(dst), fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (err) *err = "копирование не удалось: " + src + " -> " + dst + " (" + ec.message() + ")";
        return false;
    }
    return true;
}
bool writeFileText(const std::string& p, const std::string& text, std::string* err) {
    fs::path pp = strToPath(p);
    std::error_code ec;
    if (pp.has_parent_path()) fs::create_directories(pp.parent_path(), ec);
    std::ofstream out(pp, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (err) *err = "не открылся для записи: " + p;
        return false;
    }
    out.write(text.data(), std::streamsize(text.size()));
    out.close();
    if (!out) {
        if (err) *err = "ошибка записи: " + p;
        return false;
    }
    return true;
}
bool readFileText(const std::string& p, std::string* out, std::string* err) {
    std::ifstream in(strToPath(p), std::ios::binary);
    if (!in) {
        if (err) *err = "не открылся: " + p;
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}
std::vector<std::string> listDirFiles(const std::string& p) {
    std::vector<std::string> v;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(strToPath(p), ec))
        if (e.is_regular_file()) v.push_back(pathToStr(e.path().filename()));
    std::sort(v.begin(), v.end());
    return v;
}
bool pathIsSep(char c) { return c == '/' || c == '\\'; }

// ================================================================= локи

namespace {
struct LockFiles {
    std::string rootLock, instLock;
    bool held = false;
} g_locks;

bool writePidLock(const std::string& path, std::string* err) {
    // если уже лежит живой чужой pid — отказ
    std::string old;
    if (readFileText(path, &old, nullptr)) {
        long long pid = 0;
        try { pid = std::stoll(trim(old)); } catch (...) {}
        int64_t self =
#ifdef _WIN32
            int64_t(GetCurrentProcessId());
#else
            int64_t(getpid());
#endif
        if (pid > 0 && pid != self && pidAlive(pid)) {
            if (err) *err = "лаунчер уже запущен (pid " + std::to_string(pid) + ")";
            return false;
        }
    }
    int64_t self =
#ifdef _WIN32
        int64_t(GetCurrentProcessId());
#else
        int64_t(getpid());
#endif
    return writeFileText(path, std::to_string(self), err);
}
} // namespace

bool pidAlive(int64_t pid) {
    if (pid <= 0) return false;
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!h) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
#else
    return kill(pid_t(pid), 0) == 0;
#endif
}

bool acquireLocks(std::string* err) {
    mkDir(dataRoot());
    mkDir(instanceDir());
    g_locks.rootLock = dataRoot() + "/.lock";
    g_locks.instLock = instanceDir() + "/.lock";
    if (!writePidLock(g_locks.rootLock, err)) return false;
    if (!writePidLock(g_locks.instLock, err)) return false;
    g_locks.held = true;
    return true;
}

void releaseLocks() {
    if (!g_locks.held) return;
    std::error_code ec;
    fs::remove(strToPath(g_locks.rootLock), ec);
    fs::remove(strToPath(g_locks.instLock), ec);
    g_locks.held = false;
}

// ================================================================= лог

namespace {
std::mutex g_logMu;
std::deque<std::pair<int, std::string>> g_log;
} // namespace

std::string logFilePath() { return instanceDir() + "/samogon.log"; }

void logLine(LogLevel lv, const std::string& msg) {
    static const char* tag[] = {"INFO", "OK", "WARN", "ERR"};
    int lvIdx = int(lv);
    {
        std::lock_guard<std::mutex> lk(g_logMu);
        g_log.push_back({lvIdx, msg});
        while (g_log.size() > 600) g_log.pop_front();
    }
    std::error_code ec;
    fs::create_directories(strToPath(instanceDir()), ec);
    std::ofstream out(strToPath(logFilePath()), std::ios::app | std::ios::binary);
    if (out) {
        auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char ts[32];
        std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
        out << ts << " [" << tag[lvIdx] << "] " << msg << "\n";
    }
    std::fprintf(stderr, "[%s] %s\n", tag[lvIdx], msg.c_str());
}

std::vector<std::pair<int, std::string>> logTail(int n) {
    std::lock_guard<std::mutex> lk(g_logMu);
    std::vector<std::pair<int, std::string>> v;
    int start = int(g_log.size()) - n;
    if (start < 0) start = 0;
    for (int i = start; i < int(g_log.size()); i++) v.push_back(g_log[i]);
    return v;
}

// ================================================================= конфиг

Config cfgLoad() {
    Config c;
    std::string text;
    if (!readFileText(configPath(), &text, nullptr)) return c;
    try {
        auto j = nlohmann::json::parse(text);
        c.gameDir = j.value("gameDir", "");
        c.exe = j.value("exe", "");
        if (j.contains("extra") && j["extra"].is_object()) c.extra = j["extra"];
        c.loaded = true;
    } catch (...) {
        logLine(LogLevel::Err, "config.json повреждён — используются дефолты");
    }
    return c;
}

bool cfgSave(const Config& c, std::string* err) {
    nlohmann::json j;
    j["gameDir"] = c.gameDir;
    j["exe"] = c.exe;
    j["extra"] = c.extra;
    return writeFileText(configPath(), j.dump(2), err);
}

void cfgMigrateLegacy() {
    if (fileExists(configPath())) return;
    std::string legacy = exeDir() + "/config.json";
    if (!fileExists(legacy)) return;
    std::string text;
    if (!readFileText(legacy, &text, nullptr)) return;
    try {
        auto j = nlohmann::json::parse(text);
        Config c;
        c.gameDir = j.value("gameDir", "");
        c.exe = j.value("exe", "");
        if (j.contains("extra") && j["extra"].is_object()) c.extra = j["extra"];
        std::string err;
        if (cfgSave(c, &err))
            logLine(LogLevel::Ok, "конфиг перенесён из старой установки: " + legacy);
        // свежие дефолты железа, если настроек ещё нет
        if (!c.extra.contains("settings")) {
            c.extra["settings"] = defaultSettings3050();
            cfgSave(c, nullptr);
        }
    } catch (...) {
    }
}

// ================================================================= коды выхода

namespace {
struct ExitEntry {
    int64_t code;
    const char* shortMsg;
    const char* full;
};
const ExitEntry kExits[] = {
    {3221225781LL, "не найдена DLL",
     "0xC0000135: у exe нет обязательной DLL - обычно нужен VC++ Redistributable x64 либо рядом нет файлов игры"},
    {3221225794LL, "сбой инициализации DLL",
     "0xC0000142: DLL не инициализировалась - мешает антивирус или битые рантаймы"},
    {3221225595LL, "несовместимость разрядности",
     "0xC000007B: exe другой разрядности (x86/x64)"},
    {3221225477LL, "крэш при старте",
     "0xC0000005: нарушение доступа - проверь целостность файлов и драйверы"},
    {2, "файл не найден", "файл не найден по пути"},
    {126, "не найдена DLL", "Win32-126: не найдена зависимость DLL - поставь VC++ Redistributable x64"},
    {127, "не найдена точка входа", "Win32-127: точка входа не найдена - DLL не той версии"},
    {193, "не exe-файл", "Win32-193: файл не запускается как exe"},
    {9009, "exe не найден", "Win32-9009: путь не найден"},
    {1, "общая ошибка", "процесс завершился с общей ошибкой"},
    {0, "", ""},
};
const ExitEntry* findExit(int64_t c) {
    for (int i = 0; kExits[i].code != 0 || i == 0; i++) {
        if (kExits[i].code == c) return &kExits[i];
        if (i > 0 && kExits[i].code == 0) break;
    }
    // ручной обход: последний элемент — пустой маркер
    for (const auto& e : kExits)
        if (e.code == c && e.code != 0) return &e;
    return nullptr;
}
} // namespace

std::string decodeExit(int64_t code) {
    auto* e = findExit(code);
    return e ? e->shortMsg : "";
}
std::string decodeExitFull(int64_t code) {
    auto* e = findExit(code);
    return e ? e->full : "";
}

// ---------- версии ----------
bool newerVer(const std::string& have, const std::string& candidate) {
    auto parts = [](std::string s) {
        std::vector<int> out;
        while (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
        std::string cur;
        for (char c : s) {
            if (c == '.') {
                out.push_back(cur.empty() ? 0 : std::atoi(cur.c_str()));
                cur.clear();
            } else if (isdigit((unsigned char)c))
                cur.push_back(c);
            else
                break;
        }
        out.push_back(cur.empty() ? 0 : std::atoi(cur.c_str()));
        return out;
    };
    auto a = parts(have), b = parts(candidate);
    size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        int ia = i < a.size() ? a[i] : 0, ib = i < b.size() ? b[i] : 0;
        if (ib != ia) return ib > ia;
    }
    return false;
}

// ================================================================= дефолты 3050

nlohmann::json defaultSettings3050() {
    nlohmann::json s = nlohmann::json::object();
    s["qPreset"] = "4.8";               // Высокий
    s["qRes"] = "0";                    // 1920x1080
    s["qRt"] = false;                   // без RT
    s["qFgMul"] = "2x";                 // MFG 2x (ASCII: переносимо между сборками)
    s["qRain"] = true;
    s["qUpscale"] = "DLSS 5 · Качество";
    s["qCap"] = "60";
    s["gfxTexPool"] = "2048";
    s["gfxTraffic"] = "40";
    s["gfxPop"] = "45";
    s["gfxPreload"] = true;
    s["gfxVsync"] = false;
    return s;
}

// ================================================================= утилиты

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}
bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (char(tolower((unsigned char)a[i])) != char(tolower((unsigned char)b[i]))) return false;
    return true;
}
std::string toLower(std::string s) {
    for (char& c : s) c = char(tolower((unsigned char)c));
    return s;
}

} // namespace sg
