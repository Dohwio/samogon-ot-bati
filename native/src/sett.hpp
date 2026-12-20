// sett.hpp — каталог настроек VODKA/larp (ground truth: crates/larp-game/src/settings.rs),
// settings.ini (формат crates/larp-hle/src/settings/file.rs), VRAM-рекомендации
// (launcher pcsetup::recommended_preset), бэкапы сейвов (save_import/backup.rs).
#pragma once
#include "json.hpp"
#include <string>
#include <vector>

namespace sett {

// ---------- каталог ----------
enum class Page { Picture, Untested };
struct Choice {
    const char* text; // значение в ini/env (как в игре)
    Choice() : text("") {}
    Choice(const char* t) : text(t) {}
};
struct Def {
    const char* key;   // ключ VODKA (resolution, rain_fix, ...)
    const char* label; // подпись в UI (рус.)
    const char* env;   // LARP_* или nullptr = settings.ini only
    Page page;
    std::vector<Choice> choices; // пусто = свободное число (см. numMin/numMax)
    double numMin = 0, numMax = 0;
    bool numStep1 = false; // целые числа через единицу
};
const std::vector<Def>& catalog();
const Def* find(const std::string& key);

// текущее значение ключа из config.extra["settings"]["v"][key] ("" = не задано)
std::string get(const nlohmann::json& settings, const std::string& key);
// положить значение ("" — убрать ключ)
void set(nlohmann::json& settings, const std::string& key, const std::string& val);
// индекс выбора для combo (-1 = не из списка / свободное число)
int choiceIndex(const Def& d, const std::string& val);
// значения для combo (для числовых — список от numMin..numMax)
std::vector<std::string> comboItems(const Def& d);

// ---------- settings.ini (LARP_DATA_DIR/7952987A/settings.ini) ----------
// записать все заданные ключи (env и ini-only) в формате игры: секции, key = value
bool iniWrite(const std::string& dataDir, const nlohmann::json& settings, std::string* err = nullptr);
// прочитать ini в settings["v"] (не затирая существующее)
bool iniRead(const std::string& dataDir, nlohmann::json& settings);
// путь: <dataDir>/7952987A/settings.ini
std::string iniPath(const std::string& dataDir);
std::string gameDataDir(const std::string& dataDir); // <dataDir>/7952987A

// ---------- VRAM -> рекомендация (как у VODKA, точь-в-точь) ----------
struct Preset {
    const char* console; // series-s | series-x
    const char* texture; // "default" | "2 levels down"
    bool constrained;
};
Preset recommendedPreset(double vramGb);

// ---------- бэкапы сейвов (VODKA-формат) ----------
// <dataDir>/7952987A/saves-backup-v1-<nanos>/{backup.json,saves/}
struct BackupInfo {
    std::string id;      // saves-backup-v1-<nanos>
    std::string path;    // полный путь
    uint64_t created = 0; // nanos
    std::string reason;
};
// создать бэкап activeSaves -> новый слот; reason: "manual" | "launch"
bool backupCreate(const std::string& dataDir, const std::string& reason, std::string* err = nullptr);
// список бэкапов (новые первыми)
std::vector<BackupInfo> backupList(const std::string& dataDir);
// распаковать бэкап id в activeSaves
bool backupRestore(const std::string& dataDir, const std::string& id, std::string* err = nullptr);
// хранение: не более slots, не удалять свежий и младше суток (как у VODKA)
void backupPrune(const std::string& dataDir, int slots = 5);

} // namespace sett
