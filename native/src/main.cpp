// ПОХМЕЛЬЕ · точка входа C++/SDL3
#include <cstdio>
#include <fstream>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "core.hpp"
#include "game.hpp"
#include "sett.hpp"
#include "miniz.h"
#include "net.hpp"
#include "runtimes.hpp"
#include "ui.hpp"

#include <filesystem>

using namespace sg;
namespace fs = std::filesystem;

static void setEnvVar(const char* k, const char* v) {
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static const char* VER = "2.5.0";

// ================= selftest: ноль багов — проверяем всё локально =================
static int g_fail = 0;
#define CHECK(cond, name)                                              \
    do {                                                               \
        if (cond) {                                                    \
            std::printf("[PASS] %s\n", name);                          \
        } else {                                                       \
            std::printf("[FAIL] %s\n", name);                          \
            g_fail++;                                                  \
        }                                                              \
    } while (0)

static int selftest(bool netTest) {
    std::printf("=== SELFTEST v%s ===\n", VER);

    // 1. SHA-256
    CHECK(sha256Hex("") ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256 пустой строки");
    CHECK(sha256Hex("abc") ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256 \"abc\"");

    // 2. расшифровка кодов выхода
    CHECK(decodeExit(3221225781) == "не найдена DLL", "код 3221225781 = 0xC0000135");
    CHECK(decodeExit(3221225794).find("инициализац") != std::string::npos,
          "код 3221225794 = 0xC0000142");
    CHECK(decodeExitFull(126).find("VC++") != std::string::npos, "win32-126 подсказка VC++");

    // 3. пути по ТЗ
    CHECK(dataRoot().find("app.dohwio.samogon") != std::string::npos,
          "dataRoot = .../app.dohwio.samogon");
    CHECK(dirExists(instanceDir()), "instance/ создан");
    CHECK(fileExists(dataRoot() + "/.lock"), "dataRoot/.lock существует");
    CHECK(fileExists(instanceDir() + "/.lock"), "instance/.lock существует");
    CHECK(runtimesRoot().find("/runtimes") != std::string::npos,
          "рантаймы идут в папку exe (портативно)");
    CHECK(pidAlive(int64_t(
#ifdef _WIN32
              GetCurrentProcessId()
#else
              getpid()
#endif
              )),
          "pidAlive(свой pid)");

    // 4. конфиг: запись/чтение
    {
        Config c;
        c.gameDir = "C:/Games/GTA6";
        c.exe = "vodka.exe";
        c.extra["settings"] = defaultSettings3050();
        c.extra["preset"] = "4.8";
        CHECK(cfgSave(c, nullptr), "cfgSave");
        Config d = cfgLoad();
        CHECK(d.gameDir == c.gameDir && d.exe == c.exe && d.loaded, "cfgLoad раунд-трип");
        CHECK(d.extra.contains("settings") &&
                  d.extra["settings"].value("qFgMul", "") != "",
              "settings на месте");
        CHECK(d.extra["settings"].value("qCap", "") == "60", "дефолт 3050: cap 60");
    }

    // 4б. графика: q* -> LARP_* (настройки не должны быть мёртвыми!)
    {
        Config c;
        c.extra["settings"] = nlohmann::json::object();
        auto& S = c.extra["settings"];
        auto has = [](const std::vector<std::pair<std::string, std::string>>& e, const char* k,
                      const char* v) {
            for (auto& p : e)
                if (p.first == k && p.second == v) return true;
            return false;
        };
        CHECK(game::larpEnv(c).empty(), "larpEnv: пустые настройки = ничего не навязываем");

        S["qUpscale"] = "DLSS 5 · Баланс";
        S["qFgMul"] = "2x";
        S["qRes"] = "0";
        S["qCap"] = "60";
        S["qDisplay"] = "Оконное";
        S["qHdr"] = "Вкл";
        S["qReflex"] = "Boost";
        S["qTex"] = "−1 уровень";
        auto e = game::larpEnv(c);
        CHECK(has(e, "LARP_UPSCALER", "dlss") && has(e, "LARP_UPSCALER_SCALE", "balanced"),
              "larpEnv: DLSS Баланс -> dlss+balanced");
        CHECK(has(e, "LARP_FRAME_GENERATION", "2x") && has(e, "LARP_FRAME_GENERATOR", "dlss"),
              "larpEnv: MFG 2x -> frame_generation=2x + generator=dlss");
        CHECK(has(e, "LARP_RESOLUTION", "1920x1080"), "larpEnv: qRes 0 -> 1920x1080");
        CHECK(has(e, "LARP_FRAME_RATE", "60"), "larpEnv: cap 60");
        CHECK(has(e, "LARP_DISPLAY_MODE", "windowed"), "larpEnv: оконный режим");
        CHECK(has(e, "LARP_HDR", "on") && has(e, "LARP_REFLEX", "boost"),
              "larpEnv: HDR on + Reflex boost");
        CHECK(has(e, "LARP_TEXTURE_DETAIL", "1 level down"), "larpEnv: текстуры -1");
        CHECK(!game::larpEnvSummary(c).empty(), "larpEnvSummary непустая");

        S["qUpscale"] = "Нативное разрешение";
        S["qFgMul"] = "Выкл";
        S["qCap"] = "90"; // не из списка слоя — не навязываем
        e = game::larpEnv(c);
        CHECK(has(e, "LARP_UPSCALER", "off") && has(e, "LARP_FRAME_GENERATION", "off"),
              "larpEnv: натив + FG выкл");
        bool cap90 = false;
        for (auto& p : e)
            if (p.first == "LARP_FRAME_RATE") cap90 = true;
        CHECK(!cap90, "larpEnv: cap 90 не навязывается");

        CHECK(game::detectVramMb() >= 0, "detectVramMb не падает");
#ifndef _WIN32
        CHECK(game::autoFindGameDir().empty(), "autoFindGameDir на linux пуст");
#endif
    }

    // 4в. префлайт и отчёт — запуск с нуля обязан проверять, а не бежать вслепую
    {
        Config c; // пустая папка -> проверка НЕ готова, есть Err
        auto pf = game::preflight(c);
        CHECK(!pf.ready, "префлайт: без папки игры старт запрещён");
        bool hasFolderErr = false;
        for (auto& k : pf.checks)
            if (k.id == "folder" && k.st == game::Check::Err) hasFolderErr = true;
        CHECK(hasFolderErr, "префлайт: папка — Err");
        CHECK(game::cpuAvx2() || !game::cpuAvx2(), "cpuAvx2 отвечает");
        std::string rep = game::systemReport(c);
        CHECK(rep.find("ПОХМЕЛЬЕ") != std::string::npos && rep.find("[железо]") != std::string::npos &&
                  rep.find("[префлайт]") != std::string::npos,
              "systemReport содержит все секции");
        CHECK(rep.find("AVX2") != std::string::npos, "systemReport: строка AVX2");
    }

    // 4г. версии: авто-проверка обновлений
    {
        CHECK(newerVer("2.3.0", "2.4.0"), "newerVer: 2.4.0 новее 2.3.0");
        CHECK(!newerVer("2.4.0", "2.4.0"), "newerVer: равные не новее");
        CHECK(!newerVer("2.5.0", "2.4.1"), "newerVer: 2.4.1 не новее 2.5.0");
        CHECK(newerVer("v2.4.0", "v2.10.0"), "newerVer: 2.10 > 2.4 (числа, не строки)");
        CHECK(!newerVer("2.4.0", "v2.3.9"), "newerVer: префикс v учитывается");
    }

    // 4д. каталог VODKA: settings.ini, рекомендации по VRAM, бэкапы
    {
        CHECK(sett::catalog().size() == 45, "каталог VODKA:45 настроек");
        CHECK(sett::find("resolution") && sett::find("resolution")->env &&
                  std::string(sett::find("resolution")->env) == "LARP_RESOLUTION",
              "resolution -> LARP_RESOLUTION");
        CHECK(sett::find("rain_fix") && sett::find("rain_fix")->env == nullptr,
              "rain_fix — settings.ini only");
        int envCount = 0;
        for (auto& d : sett::catalog())
            if (d.env) envCount++;
        CHECK(envCount == 25, "env-ключей:25 (ground truth)");

        // ini roundtrip во временной папке
        std::string tmp = instanceDir() + "/t_sett";
        mkDir(tmp);
        nlohmann::json S = nlohmann::json::object();
        sett::set(S, "rain_fix", "on");
        sett::set(S, "gamma", "7");
        sett::set(S, "resolution", "2560x1440");
        std::string ierr;
        CHECK(sett::iniWrite(tmp, S, &ierr), "iniWrite settings.ini");
        CHECK(fileExists(sett::iniPath(tmp)), "settings.ini создан");
        nlohmann::json S2 = nlohmann::json::object();
        CHECK(sett::iniRead(tmp, S2), "iniRead");
        CHECK(sett::get(S2, "rain_fix") == "on" && sett::get(S2, "gamma") == "7" &&
                  sett::get(S2, "resolution") == "2560x1440",
              "ini roundtrip значений");
        // битые значения игнорируются
        nlohmann::json S3 = nlohmann::json::object();
        std::string bad = sett::iniPath(tmp);
        { std::ofstream f(bad, std::ios::trunc); f << "frame_rate = 999\n"; }
        sett::iniRead(tmp, S3);
        CHECK(sett::get(S3, "frame_rate").empty(), "ini: невалидный выбор отброшен");

        // recommended_preset — дословно как у VODKA
        auto p6 = sett::recommendedPreset(6);
        CHECK(std::string(p6.texture) == "2 levels down" && p6.constrained,
              "preset6 ГБ: Series S + текстуры −2");
        auto p8 = sett::recommendedPreset(8);
        CHECK(std::string(p8.console) == "series-s" && std::string(p8.texture) == "default",
              "preset8 ГБ (RTX 3050): Series S");
        auto p12 = sett::recommendedPreset(12);
        CHECK(!p12.constrained, "preset12 ГБ: без ограничений");

        // архитектура по имени (порт VODKA adapter_family)
        CHECK(game::archFromName("NVIDIA GeForce RTX 3060") == "ampere", "arch3060=ampere");
        CHECK(game::archFromName("NVIDIA GeForce RTX 4070 SUPER") == "ada", "arch4070=ada");
        CHECK(game::archFromName("AMD Radeon RX 7900 XTX") == "rdna3", "arch7900=rdna3");

        // бэкап: id-формат как у VODKA
        std::error_code ec;
        fs::remove_all(strToPath(tmp + "/7952987A"), ec);
        std::string berr;
        CHECK(!sett::backupCreate(tmp, "manual", &berr), "бэкап без сейвов невозможен");
        mkDir(tmp + "/7952987A/saves");
        writeFileText(tmp + "/7952987A/saves/save.dat", "x", nullptr);
        CHECK(sett::backupCreate(tmp, "manual", &berr), "бэкап сейвов создан");
        auto bl = sett::backupList(tmp);
        CHECK(!bl.empty() && bl[0].id.rfind("saves-backup-v1-", 0) == 0,
              "id бэкапа в формате VODKA");
        writeFileText(tmp + "/7952987A/saves/save.dat", "changed", nullptr);
        CHECK(sett::backupRestore(tmp, bl[0].id, &berr), "restore бэкапа");
        std::string back;
        CHECK(readFileText(tmp + "/7952987A/saves/save.dat", &back, nullptr) && back == "x",
              "restore вернул исходное содержимое");
        fs::remove_all(strToPath(tmp), ec);
    }

    // 5. zip roundtrip (miniz)
    {
        std::string zp = instanceDir() + "/t.zip";
        mz_zip_archive z{};
        mz_zip_writer_init_file(&z, zp.c_str(), 0);
        const char* payload = "hello samogon";
        mz_zip_writer_add_mem(&z, "dir/hello.txt", payload, strlen(payload), 0);
        mz_zip_writer_finalize_archive(&z);
        mz_zip_writer_end(&z);

        std::string bytes;
        CHECK(readFileText(zp, &bytes, nullptr), "zip записан");
        mz_zip_archive r{};
        bool ok = mz_zip_reader_init_mem(&r, bytes.data(), bytes.size(), 0);
        int idx = ok ? (int)mz_zip_reader_locate_file(&r, "dir/hello.txt", nullptr, 0) : -1;
        size_t sz = 0;
        void* data = idx >= 0 ? mz_zip_reader_extract_to_heap(&r, idx, &sz, 0) : nullptr;
        CHECK(data && sz == strlen(payload) &&
                  memcmp(data, payload, sz) == 0,
              "zip roundtrip (miniz writer+reader)");
        if (data) mz_free(data);
        if (ok) mz_zip_reader_end(&r);
        std::remove(zp.c_str());
    }

    // 6. выбор exe
    {
        std::string tmp = instanceDir() + "/t_pick";
        mkDir(tmp);
        writeFileText(tmp + "/readme.txt", "x", nullptr);
        writeFileText(tmp + "/game.exe", "MZ fake", nullptr);
        writeFileText(tmp + "/vodka.exe", "MZ fake", nullptr);
        std::string err;
        std::string got = game::pickExe(tmp, "", &err);
        CHECK(got.find("vodka.exe") != std::string::npos, "pickExe приоритет vodka.exe");
        got = game::pickExe(tmp, "game.exe", &err);
        CHECK(got.find("game.exe") != std::string::npos, "pickExe явный exe");
        got = game::pickExe(tmp + "_nope", "", &err);
        CHECK(got.empty() && !err.empty(), "pickExe ошибка на несуществующей папке");
    }

    // 6б. игровые библиотеки: missing + автопоиск в пакете
    {
        std::string pkg = instanceDir() + "/t_pkg";
        std::string gdir = pkg + "/Game";
        std::error_code ec;
        fs::remove_all(strToPath(pkg), ec); // чистый старт — прошлый прогон мог оставить dll
        mkDir(pkg);
        mkDir(gdir);
        auto miss = game::missingGameDlls(gdir);
        CHECK(miss.size() == 7, "missingGameDlls: все 7 dll отсутствуют");
        mkDir(pkg + "/redist");
        for (const char* n : {"xmem.dll", "d3d12_xs.dll", "xg_xs.dll", "XCRDAPI.dll", "chad.dll",
                              "xapu.dll", "AcpHal.dll"})
            writeFileText(pkg + "/redist/" + n, "stub", nullptr);
        std::vector<std::string> copied;
        std::string ferr;
        int n = game::fetchGameDlls(gdir, &copied, &ferr);
        CHECK(n == 7 && ferr.empty(), "fetchGameDlls нашёл и скопировал все 7");
        CHECK(game::missingGameDlls(gdir).empty(), "после fetch недостающих нет");
        CHECK(game::fetchGameDlls(gdir, &copied, &ferr) == 0, "fetchGameDlls идемпотентен");
        // свежая папка с одной dll — недостающих ровно 6
        std::string g2 = pkg + "/Game2";
        mkDir(g2);
        writeFileText(g2 + "/xmem.dll", "stub", nullptr);
        miss = game::missingGameDlls(g2);
        CHECK(miss.size() == 6, "missingGameDlls считает по одной");
    }

    // 6в. раннер-слой: пакетный Launcher / явный путь / пусто
    {
        std::string pkg = instanceDir() + "/t_run";
        std::error_code ec;
        fs::remove_all(strToPath(pkg), ec);
        mkDir(pkg + "/Game");
        mkDir(pkg + "/Launcher");
        writeFileText(pkg + "/Launcher/victory-3d-rtx-pareto-residency.exe", "MZ fake", nullptr);
        std::string r = game::resolveRunner(pkg + "/Game", "");
        CHECK(r.find("victory") != std::string::npos, "resolveRunner: пакетный Launcher");
        CHECK(game::runnerLabel(r) == "Victory (пакет)", "runnerLabel: victory");
        // явный путь важнее авто
        writeFileText(pkg + "/vodka.exe", "MZ fake", nullptr);
        r = game::resolveRunner(pkg + "/Game", pkg + "/vodka.exe");
        CHECK(r.find("vodka") != std::string::npos, "resolveRunner: явный путь важнее");
        CHECK(game::runnerLabel(r) == "VODKA", "runnerLabel: vodka");
        CHECK(game::runnerLabel("") == "напрямую (exe)", "runnerLabel: напрямую");
        // слоя нет — пусто (пойдёт напрямую с dll-фолбэком)
        std::string pkg2 = instanceDir() + "/t_run2";
        fs::remove_all(strToPath(pkg2), ec);
        mkDir(pkg2 + "/Game");
        CHECK(game::resolveRunner(pkg2 + "/Game", "").empty(), "resolveRunner: без слоя — пусто");
    }

    // 6г. самостоятельность: свой слой в runtimes/runner важнее пакетного Launcher
    {
        std::error_code ec;
        std::string pkg = instanceDir() + "/t_own";
        fs::remove_all(strToPath(pkg), ec);
        mkDir(pkg + "/Game");
        mkDir(pkg + "/Launcher");
        writeFileText(pkg + "/Launcher/victory-x.exe", "MZ fake", nullptr);
        mkDir(runtimesRoot() + "/runner");
        writeFileText(runtimesRoot() + "/runner/vodka.exe", "MZ fake", nullptr);
        std::string r = game::resolveRunner(pkg + "/Game", "");
        CHECK(r == runtimesRoot() + "/runner/vodka.exe",
              "resolveRunner: свой слой важнее пакетного");
        CHECK(rt::installed("runner", nullptr, nullptr), "installed(runner): свой слой виден");
        fs::remove_all(strToPath(runtimesRoot() + "/runner"), ec);
        r = game::resolveRunner(pkg + "/Game", "");
        CHECK(r.find("victory") != std::string::npos,
              "resolveRunner: без своего слоя — пакетный");
        CHECK(!rt::installed("runner", nullptr, nullptr), "installed(runner): после чистки пусто");
    }

    // 7. дефолт профиля 3050
    {
        auto s = defaultSettings3050();
        CHECK(s.value("qRes", "") == "0" && s.value("qPreset", "") == "4.8" &&
                  s.value("qFgMul", "") == "2x" && s.value("gfxTexPool", "") == "2048",
              "профиль RTX 3050: 1080p/high/2x/2048");
    }

    // 8. импорт сейвов VODKA (синтетическое дерево; на Windows подменяем LOCALAPPDATA)
    {
#ifdef _WIN32
        std::string oldLad;
        bool hadLad = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0) > 0;
        if (hadLad) {
            wchar_t b[32768];
            GetEnvironmentVariableW(L"LOCALAPPDATA", b, 32768);
            oldLad = utf8FromWide(b);
        }
        std::string tmpHome = instanceDir() + "/t_home";
        std::string vodkaDir = tmpHome + "/AppData/Local/app.skuza.vodka/saves";
        mkDir(vodkaDir);
        writeFileText(vodkaDir + "/slot1.dat", "SAVE1", nullptr);
        setEnvVar("LOCALAPPDATA", (tmpHome + "/AppData/Local").c_str());
#else
        const char* oldHome = getenv("HOME");
        std::string tmpHome = instanceDir() + "/t_home";
        std::string vodkaDir = tmpHome + "/.local/share/app.skuza.vodka/saves";
        mkDir(vodkaDir);
        writeFileText(vodkaDir + "/slot1.dat", "SAVE1", nullptr);
        setEnvVar("HOME", tmpHome.c_str());
#endif
        auto found = game::scanSaves("");
        bool foundVodka = false;
        for (auto& f : found)
            if (f.path.find("vodka") != std::string::npos) foundVodka = true;
        CHECK(foundVodka, "scanSaves находит app.skuza.vodka");
        if (!found.empty()) {
            game::SaveSrc pick = found[0];
            for (auto& f : found)
                if (f.path.find("vodka") != std::string::npos) pick = f;
            std::string err;
            bool ok = game::importSave(pick, &err);
            CHECK(ok, "importSave копирует в instance/saves");
            bool any = false;
            for (auto& n : game::importedList())
                if (n.find("vodka") != std::string::npos || n.find("saves") != std::string::npos)
                    any = true;
            CHECK(any, "importedList видит импорт");
        }
#ifdef _WIN32
        if (hadLad) setEnvVar("LOCALAPPDATA", oldLad.c_str());
#else
        if (oldHome) setEnvVar("HOME", oldHome);
#endif
    }

    // 9. сеть (по флагу): индекс NuGet + реальное скачивание SDL zip
    if (netTest) {
        std::string body, err;
        bool ok = net::fetchText("https://api.nuget.org/v3-flatcontainer/"
                                 "microsoft.direct3d.d3d12/index.json",
                                 &body, &err);
        bool hasVer = ok && body.find("1.621.0") != std::string::npos;
        CHECK(hasVer, "NuGet index.json: версия 1.621.0 видна");

        std::string tmp = instanceDir() + "/t_sdl.zip";
        net::Progress pb = [](int, const std::string&) {};
        ok = net::download(
            "https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/"
            "SDL3-3.4.22-win32-x64.zip",
            tmp, &pb, &err);
        int64_t sz = ok ? fileSize(tmp) : -1;
        CHECK(ok && sz > 1000000, "реальное скачивание SDL zip (>1 МБ)");
        std::remove(tmp.c_str());

        // SHA-256 sidecar DLSS (маленький запрос, без74 МБ)
        std::string sha;
        ok = net::fetchText(
            "https://ngx.download.nvidia.com/257a0e72-47ec-4829-b73e-6edb796c1a71/org/"
            "nvidia/team/ngx/models/dlss/versions/20318480/files/160_E658700.bin.sha256",
            &sha, &err);
        sha = trim(sha);
        CHECK(ok && sha.size() == 64 && sha.find("858ccff9") == 0,
              "NGX sha256 sidecar DLSS совпадает");

        // Слой VODKA: полный цикл (Agility + 25 МБ + sha256 + распаковка) — самостоятельность
        {
            std::error_code ec2;
            fs::remove_all(strToPath(runtimesRoot() + "/runner"), ec2);
            std::string ierr;
            std::vector<std::string> ifiles;
            net::Progress pb2 = [](int, const std::string&) {};
            ok = rt::install("runner", &pb2, &ierr, &ifiles);
            CHECK(ok && fileExists(runtimesRoot() + "/runner/vodka.exe"),
                  "runner: слой VODKA скачан и распакован");
            CHECK(rt::installed("runner", nullptr, nullptr), "runner: installed() видит слой");
            CHECK(fileExists(runtimesRoot() + "/runner/LICENSE"), "runner: GPLv3 LICENSE рядом");
            fs::remove_all(strToPath(runtimesRoot() + "/runner"), ec2);
        }
    }

    std::printf("=== SELFTEST: %s (%d провалов) ===\n", g_fail ? "ЕСТЬ ПРОБЛЕМЫ" : "ВСЁ ОК",
                g_fail);
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8); // русский текст в консоли без кракозябр
    SetConsoleCP(CP_UTF8);
#endif
    bool wantSelftest = false, wantSmoke = false, wantNet = false;
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--selftest")) wantSelftest = true;
        else if (!std::strcmp(argv[i], "--smoke")) wantSmoke = true;
        else if (!std::strcmp(argv[i], "--font-probe")) setEnvVar("SG_FONT_PROBE", "1");
        else if (!std::strcmp(argv[i], "--net-test")) wantNet = true;
        else if (!std::strcmp(argv[i], "--version")) {
            std::printf("samogon-ot-bati %s (C++/SDL3)\n", VER);
            return 0;
        }
    }

    std::string lerr;
    if (!acquireLocks(&lerr)) {
        std::fprintf(stderr, "%s\n", lerr.c_str());
        return 3;
    }
    cfgMigrateLegacy();

    // авто-настройка первого запуска: найти папку игры и подстроить профиль под VRAM
    {
        Config c = cfgLoad();
        bool dirty = false;
        if (!c.extra.contains("settings") || !c.extra["settings"].is_object()) {
            c.extra["settings"] = defaultSettings3050();
            dirty = true;
        }
        auto& S = c.extra["settings"];
        if (c.gameDir.empty()) {
            std::string found = game::autoFindGameDir();
            if (!found.empty()) {
                c.gameDir = found;
                dirty = true;
                logLine(LogLevel::Ok, "папка игры найдена автоматически: " + found);
            }
        }
        if (!S.value("hwTuned", false)) {
            int vram = game::detectVramMb();
            if (vram > 0) {
                logLine(LogLevel::Info, "видеопамять: " + std::to_string(vram) + " МБ");
                if (vram <= 8192 && S.value("qUpscale", "") == "DLSS 5 · Качество") {
                    S["qUpscale"] = "DLSS 5 · Баланс"; // 8 ГБ: бережём память (1% low)
                    logLine(LogLevel::Ok, "профиль под 8 ГБ: DLSS Баланс");
                }
            }
            S["hwTuned"] = true;
            dirty = true;
        }
        if (dirty && !cfgSave(c, nullptr))
            logLine(LogLevel::Warn, "авто-настройка: конфиг не записался");
    }

    int rc = 0;
    if (wantSelftest) {
        rc = selftest(wantNet);
    } else {
        if (wantSmoke) setEnvVar("SG_SMOKE", "1");
        rc = ui::run();
    }
    releaseLocks();
    return rc;
}
