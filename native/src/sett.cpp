// sett.cpp — каталог VODKA, settings.ini, VRAM-пресет, бэкапы сейвов
#include "sett.hpp"
#include "core.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include <filesystem>

namespace fs = std::filesystem;

namespace sett {

using namespace sg; // core: mkDir/trim/iequals/pathToStr/...

#include "sett_catalog.inc"

const std::vector<Def>& catalog() {
    static const std::vector<Def> v(std::begin(kCatalog), std::end(kCatalog));
    return v;
}

const Def* find(const std::string& key) {
    for (const auto& d : catalog())
        if (key == d.key) return &d;
    return nullptr;
}

std::string get(const nlohmann::json& settings, const std::string& key) {
    try {
        if (settings.is_object() && settings.contains("v") && settings["v"].is_object()) {
            const auto& v = settings["v"];
            if (v.contains(key) && v[key].is_string()) return v[key].get<std::string>();
        }
    } catch (...) {
    }
    return "";
}

void set(nlohmann::json& settings, const std::string& key, const std::string& val) {
    try {
        if (!settings.is_object()) settings = nlohmann::json::object();
        if (!settings.contains("v") || !settings["v"].is_object())
            settings["v"] = nlohmann::json::object();
        if (val.empty())
            settings["v"].erase(key);
        else
            settings["v"][key] = val;
    } catch (...) {
    }
}

int choiceIndex(const Def& d, const std::string& val) {
    if (val.empty()) return -1;
    for (size_t i = 0; i < d.choices.size(); i++)
        if (iequals(val, d.choices[i].text)) return int(i);
    return -1;
}

std::vector<std::string> comboItems(const Def& d) {
    std::vector<std::string> out;
    if (!d.choices.empty()) {
        for (const auto& c : d.choices) out.push_back(c.text);
        return out;
    }
    if (d.numMax > d.numMin) { // числовый ряд
        for (double n = d.numMin; n <= d.numMax + 1e-9; n += 1.0) {
            long long i = (long long)(n + 1e-9);
            out.push_back(std::to_string(i));
        }
    }
    return out;
}

// ============================ settings.ini ============================

std::string gameDataDir(const std::string& dataDir) { return dataDir + "/7952987A"; }
std::string iniPath(const std::string& dataDir) { return gameDataDir(dataDir) + "/settings.ini"; }

namespace {
// значимо ли значение (входит в список выбора или числовой диапазон)
bool validValue(const Def& d, const std::string& val) {
    if (choiceIndex(d, val) >= 0) return true;
    if (d.choices.empty() && d.numMax > d.numMin) {
        char* end = nullptr;
        double n = strtod(val.c_str(), &end);
        if (end && *end == '\0' && n >= d.numMin - 1e-9 && n <= d.numMax + 1e-9) return true;
    }
    return false;
}
const char* sectionOf(const Def&) { return "picture"; } // все ключи каталога — Picture
} // namespace

bool iniWrite(const std::string& dataDir, const nlohmann::json& settings, std::string* err) {
    try {
        const std::string path = iniPath(dataDir);
        mkDir(gameDataDir(dataDir));
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (err) *err = "не открлся " + path;
            return false;
        }
        f << "; ПОХМЕЛЬЕ · настройки слоя larp (формат VODKA: key = value, секции)\n"
          << "; env-переменные при запуске имеют приоритет над этим файлом\n"
          << "[picture]\n";
        int written = 0;
        for (const auto& d : catalog()) {
            std::string val = get(settings, d.key);
            if (val.empty() || !validValue(d, val)) continue;
            f << d.key << " = " << val << "\n";
            written++;
        }
        f.flush();
        if (!f) {
            if (err) *err = "ошибка записи " + path;
            return false;
        }
        (void)written;
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

bool iniRead(const std::string& dataDir, nlohmann::json& settings) {
    const std::string path = iniPath(dataDir);
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && (unsigned char)line[0] == 0xEF) {
            // BOM
            if (line.size() >= 3 && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
                line = line.substr(3);
        }
        std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[') continue;
        auto eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(t.substr(0, eq));
        std::string val = trim(t.substr(eq + 1));
        // инлайн-комментарий
        auto sc = val.find_first_of(";#");
        if (sc != std::string::npos) val = trim(val.substr(0, sc));
        const Def* d = find(key);
        if (!d || val.empty() || !validValue(*d, val)) continue;
        // не затираем явное значение из UI (ini — источник только для пустых)
        if (get(settings, key).empty()) set(settings, key, val);
    }
    return true;
}

// ====================== VRAM -> рекомендация ======================
// Портировано с launcher/src-tauri/src/pcsetup.rs::recommended_preset (VODKA):
//   <7 ГБ  -> Series S + Texture Detail −2 (чёрные/мыльные текстуры на 6 ГБ)
//   <11 ГБ -> Series S
//   >=11 ГБ -> без ограничений
Preset recommendedPreset(double vramGb) {
    if (vramGb <= 0.0) return {"series-x", "default", false};
    if (vramGb < 7.0) return {"series-s", "2 levels down", true};
    if (vramGb < 11.0) return {"series-s", "default", true};
    return {"series-x", "default", false};
}

// ======================= бэкапы сейвов =======================
// <dataDir>/7952987A/saves-backup-v1-<nanos>/{backup.json,saves/}
// как у VODKA (launcher save_import/backup.rs), slots=5, свежий и младше
// суток не удаляются.

namespace {
uint64_t nowNanos() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count());
}
std::string activeSaves(const std::string& dataDir) {
    return gameDataDir(dataDir) + "/saves";
}
std::string backupRoot(const std::string& dataDir) { return gameDataDir(dataDir); }

void copyTree(const fs::path& from, const fs::path& to, std::error_code& ec) {
    if (!fs::exists(from, ec)) return;
    fs::create_directories(to, ec);
    for (auto it = fs::recursive_directory_iterator(from, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path rel = fs::relative(it->path(), from, ec);
        const fs::path dst = to / rel;
        if (it->is_directory(ec)) {
            fs::create_directories(dst, ec);
        } else if (it->is_regular_file(ec)) {
            fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, ec);
        }
    }
}
bool treeHasFiles(const fs::path& p) {
    std::error_code ec;
    if (!fs::exists(p, ec)) return false;
    for (auto it = fs::recursive_directory_iterator(p, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) return true;
    return false;
}
} // namespace

bool backupCreate(const std::string& dataDir, const std::string& reason, std::string* err) {
    try {
        const std::string saves = activeSaves(dataDir);
        if (!treeHasFiles(fs::path(saves))) {
            if (err) *err = "сейвов пока нет — бэкап не нужен";
            return false;
        }
        const uint64_t nanos = nowNanos();
        const std::string id = "saves-backup-v1-" + std::to_string(nanos);
        const fs::path root = fs::path(backupRoot(dataDir)) / id;
        std::error_code ec;
        fs::create_directories(root / "saves", ec);
        copyTree(fs::path(saves), root / "saves", ec);
        if (ec) {
            if (err) *err = "копирование: " + ec.message();
            return false;
        }
        std::ofstream rec(root / "backup.json", std::ios::binary | std::ios::trunc);
        rec << "{\"schema\":1,\"id\":\"" << id << "\",\"created\":" << nanos
            << ",\"slots\":5,\"reason\":\"" << reason << "\"}";
        backupPrune(dataDir, 5);
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

std::vector<BackupInfo> backupList(const std::string& dataDir) {
    std::vector<BackupInfo> out;
    std::error_code ec;
    const fs::path root(backupRoot(dataDir));
    if (!fs::exists(root, ec)) return out;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const std::string name = it->path().filename().string();
        const std::string pfx = "saves-backup-v1-";
        if (name.rfind(pfx, 0) != 0) continue;
        BackupInfo b;
        b.id = name;
        b.path = pathToStr(it->path());
        b.created = strtoull(name.c_str() + pfx.size(), nullptr, 10);
        // reason из backup.json (лучший случай)
        std::ifstream rec(it->path() / "backup.json", std::ios::binary);
        if (rec) {
            std::stringstream ss;
            ss << rec.rdbuf();
            std::string j = ss.str();
            auto p = j.find("\"reason\":\"");
            if (p != std::string::npos) {
                p += 10;
                auto e2 = j.find('"', p);
                if (e2 != std::string::npos) b.reason = j.substr(p, e2 - p);
            }
        }
        if (b.created) out.push_back(b);
    }
    std::sort(out.begin(), out.end(),
              [](const BackupInfo& a, const BackupInfo& b) { return a.created > b.created; });
    return out;
}

bool backupRestore(const std::string& dataDir, const std::string& id, std::string* err) {
    try {
        const fs::path src = fs::path(backupRoot(dataDir)) / id / "saves";
        if (!treeHasFiles(src)) {
            if (err) *err = "в бэкапе нет файлов: " + id;
            return false;
        }
        std::error_code ec;
        copyTree(src, fs::path(activeSaves(dataDir)), ec);
        if (ec) {
            if (err) *err = ec.message();
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

void backupPrune(const std::string& dataDir, int slots) {
    auto list = backupList(dataDir);
    if ((int)list.size() <= slots) return;
    const uint64_t now = nowNanos();
    const uint64_t day = uint64_t(24) * 3600 * 1000000000ull;
    for (size_t i = size_t(slots); i < list.size(); i++) {
        if (i == 0) continue;                            // свежий — всегда
        if (now - list[i].created < day) continue;       // младше суток — всегда
        std::error_code ec;
        fs::remove_all(list[i].path, ec);
    }
}

} // namespace sett
