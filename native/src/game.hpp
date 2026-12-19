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

} // namespace sg::game
