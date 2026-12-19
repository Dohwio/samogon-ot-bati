// ПОХМЕЛЬЕ · ядро (C++17): пути, конфиг, локи, лог, SHA-256, коды выхода
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "json.hpp"

namespace sg {

// ---------- SHA-256 ----------
std::string sha256Hex(const std::string& data);
std::string sha256File(const std::string& path, std::string* err = nullptr);

// ---------- пути ----------
std::string exeDir();        // папка рядом с exe — сюда ставятся рантаймы (портативно)
std::string localAppData();  // %LOCALAPPDATA% (Windows) или ~/.local/share (Linux)
std::string dataRoot();      // <LocalAppData>/app.dohwio.samogon
std::string instanceDir();   // dataRoot/instance  (конфиг, сейвы, лог)
std::string runtimesRoot();  // exeDir/runtimes
std::string configPath();    // instance/config.json

bool mkDir(const std::string& p);
bool fileExists(const std::string& p);
bool dirExists(const std::string& p);
int64_t fileSize(const std::string& p);
bool copyFileTo(const std::string& src, const std::string& dst, std::string* err = nullptr);
bool writeFileText(const std::string& p, const std::string& text, std::string* err = nullptr);
bool readFileText(const std::string& p, std::string* out, std::string* err = nullptr);
std::vector<std::string> listDirFiles(const std::string& p); // только файлы, отсортировано
bool pathIsSep(char c);

// UTF-8 <-> путь (на Windows fs::path живёт в wide-коде)
std::filesystem::path strToPath(const std::string& s);
std::string pathToStr(const std::filesystem::path& p);

// ---------- блокировки (single instance) ----------
// dataRoot/.lock       — pid лаунчера (жив, пока работает)
// instance/.lock       — pid во время работы с данными
bool acquireLocks(std::string* err);
void releaseLocks();
bool pidAlive(int64_t pid);

// ---------- лог ----------
enum class LogLevel { Info, Ok, Warn, Err };
void logLine(LogLevel lv, const std::string& msg); // пишет в файл + кольцевой буфер
std::vector<std::pair<int, std::string>> logTail(int n); // (level, text)
std::string logFilePath();

// ---------- конфиг (совместим с версией на Go: gameDir/exe/extra) ----------
struct Config {
    std::string gameDir;
    std::string exe;
    nlohmann::json extra = nlohmann::json::object();
    bool loaded = false;
};
Config cfgLoad();
bool cfgSave(const Config& c, std::string* err = nullptr);
void cfgMigrateLegacy(); // старый config.json рядом с exe -> instance/config.json

// ---------- версии ----------
// true, если candidate новее have (сравнение "2.4.0"/"v2.5.0" по числовым частям)
bool newerVer(const std::string& have, const std::string& candidate);

// ---------- коды выхода Windows ----------
// возвращает короткую расшифровку или "" (полная — decodeExitFull)
std::string decodeExit(int64_t code);
std::string decodeExitFull(int64_t code);

// ---------- настройки: дефолт профиля RTX 3050 ----------
nlohmann::json defaultSettings3050(); // qPreset/qRes/qFgMul/...

// ---------- утилиты ----------
std::string trim(const std::string& s);
bool iequals(const std::string& a, const std::string& b);
std::string toLower(std::string s);
std::string utf8FromWide(const wchar_t* w);
std::wstring wideFromUtf8(const std::string& s);

} // namespace sg
