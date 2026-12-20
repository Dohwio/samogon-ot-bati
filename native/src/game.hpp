// ПОХМЕЛЬЕ · игра: выбор exe, запуск/мониторинг, импорт сейвов VODKA
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core.hpp"

namespace sg::game {

// папка -> подходящий exe (приоритет: vodka.exe, gta6.exe, ...)
std::string pickExe(const std::string& dir, const std::string& want, std::string* err);

// ---------- игровые библиотеки (Xbox-стек: xmem, d3d12_xs, xg_xs, chad, ...) ----------
// каких dll не хватает рядом с exe (они в пакете игры, не в нашей выдаче)
std::vector<std::string> missingGameDlls(const std::string& dir);
// ищет недостающие dll в папках пакета (выше по дереву, до4 уровней) и копирует к exe;
// возвращает число скопированных, err — что так и не нашлось
int fetchGameDlls(const std::string& dir, std::vector<std::string>* copied, std::string* err);

// ---------- раннер-слой: запуск «как в водке» (victory из пакета / vodka.exe) ----------
// "" — слоя нет, игра пойдёт напрямую (тогда нужны dll рядом с exe)
std::string resolveRunner(const std::string& gameDir, const std::string& explicitPath);
std::string runnerLabel(const std::string& runner); // подпись для UI: VODKA / Victory (пакет) / ...

// готовит конфиг+рантаймы и запускает; на отказ — err
bool launch(std::string* err);
void stop();
// состояние: running, pid, последний код выхода (+расшифровка)
struct State {
    bool running = false;
    int64_t pid = 0;
    int64_t lastExit = 0;
    bool hadExit = false;
    std::string exe;
    bool hasWindow = false; // у живого процесса есть настоящее окно
    int64_t ageMs = -1;     // возраст процесса (-1 нет данных)
};
State state();

// ---------- графика: наши q*-настройки -> переменные LARP_* (env выигрывает у settings.ini) ----------
// чистая функция (тестируется в selftest); пусто — ничего не менять
std::vector<std::pair<std::string, std::string>> larpEnv(const Config& c);
// человекочитаемая сводка для журнала: "DLSS quality · MFG 2x · 1920x1080 · cap 60"
std::string larpEnvSummary(const Config& c);

// авто-поиск папки игры (корни логических дисков,1 уровень вглубь); "" — не найдено
std::string autoFindGameDir();
// видеопамять в МБ (Windows/DXGI); 0 — неизвестно
int detectVramMb();

// ================= ПРЕФЛАЙТ: запуск с нуля — сначала проверка, потом старт =================
struct Check {
    std::string id;     // machine id: folder/exe/dll/runner/hw/disk/data
    std::string title;  // «папка», «exe», ...
    enum St { Ok = 0, Warn = 1, Err = 2 } st = Ok;
    std::string detail; // что не так / что в порядке
    bool fixable = false; // можно починить автоматически (кнопка «ИСПРАВИТЬ»)
};
// все проверки без изменений системы; ready = нет Err
struct Preflight {
    std::vector<Check> checks;
    bool ready = false;
};
Preflight preflight(const Config& c);
// авто-ремонт того, что fixable: dll из папки пакета, создание каталогов
bool autoRepair(std::string* msg);
// текстовый отчёт для юзера (железо, файлы, конфиг, хвост лога) — «создать отчёт»
std::string systemReport(const Config& c);

// железо: AVX2 есть? (слой требует x86-64-v3); GPU через DXGI
bool cpuAvx2();
struct GpuInfo {
    std::string name;
    int vramMb = 0;
    int vendor = 0; // 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel
    bool d3d12 = false;
};
std::vector<GpuInfo> listGpus(); // пусто вне Windows

// ---------- сейвы VODKA ----------
struct SaveSrc {
    std::string path;   // найденная папка
    std::string label;  // подпись для UI
    int files = 0;
};
std::vector<SaveSrc> scanSaves(const std::string& gameDir);
bool importSave(const SaveSrc& src, std::string* err); // -> instance/saves/<label>
bool restoreToGame(std::string* err);                  // instance/saves/* -> gameDir
std::vector<std::string> importedList();

// ---------- PC Setup (VODKA hardware.rs / pcsetup.rs) ----------
struct HardwareInfo {
    std::string gpu;
    int vramMb = 0;
    std::string arch;   // ampere/ada/blackwell/rdna2/... (как у VODKA)
    int vendor = 0;
    std::string cpu;
    int cores = 0;
    int ramMb = 0;
    std::string os;
    int dxrTier = -1;   // -1 нет данных;0 нет RT;10 = DXR 1.0;11 = DXR 1.1
    int hags = -1;      // -1 неизвестно;0 выкл;1 вкл
    int gpuPref = -1;   // -1 нет записи;0 экономный;1 высокопроизводительный
    std::string pagefile;
    std::string nvidiaDriver;
};
HardwareInfo hwInfo();
// классификатор архитектуры по имени адаптера (порт adapter_family из VODKA)
std::string archFromName(const std::string& adapter);
// HKCU Software\\Microsoft\\DirectX\\UserGpuPreferences: -1/0/1; поставить «высокопроизводительный»
int queryGpuPreference(const std::string& exePath);
bool setGpuPreference(const std::string& exePath, bool high, std::string* err = nullptr);
// подготовка шейдеров: <runner> run <exe> --execute --console <cons> --prepare-mode full
// (блокирует до завершения — вызывать из потока)
bool prepareShaders(const Config& c, std::string* report, std::string* err);

} // namespace sg::game
