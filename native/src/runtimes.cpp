// ПОХМЕЛЬЕ · рантаймы — реализация (перенос проверенной логики с Go)
#include "runtimes.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "core.hpp"
#include "miniz.h"
#include "json.hpp"

namespace sg::rt {

namespace {

const char* kNgxNS =
    "257a0e72-47ec-4829-b73e-6edb796c1a71/org/nvidia/team/ngx";
const char* kNgxBase = "https://ngx.download.nvidia.com";
const char* kNugetBase = "https://api.nuget.org/v3-flatcontainer";
const char* kPayloadVer = "20318480"; // dlss/dlssg 310.9.16
const char* kSlVer = "134672";        // streamline 2.14.16
const char* kAppDLSS = "E658700";
const char* kAppSL = "E658703";
const char* kSdlZip =
    "https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22-win32-x64.zip";
const char* kFsrZip =
    "https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases/download/v2.0.0/"
    "FidelityFX-SDK-v2.0.0.zip";
// Слой VODKA (GPLv3, skuza) — самостоятельность лаунчера: официальный релиз, пин sha256.
// Зеркало — на случай недоступности GitHub (из РФ часто так).
const char* kVodkaZip =
    "https://github.com/skuza-oss/vodka/releases/download/v0.8.1/vodka-win64.zip";
const char* kVodkaZip2 =
    "https://git.gtahub.st/skuza/vodka/releases/download/v0.8.1/vodka-win64.zip";
const char* kVodkaSha = "e12bd35aa927ef22825e6ae130b85f83de66baf06bf6e869c755f0d3662de040";

std::string rtDir(const std::string& id) { return runtimesRoot() + "/" + id; }

// ---------- zip через miniz (память: не зависим от ANSI-путей Windows) ----------
bool readAllBytes(const std::string& p, std::vector<char>* out, std::string* err) {
    std::ifstream in(strToPath(p), std::ios::binary);
    if (!in) {
        if (err) *err = "не открылся: " + p;
        return false;
    }
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool zipExtractWanted(const std::vector<char>& zipBytes, const std::vector<std::string>& wantAnyOf,
                      bool wantPrefix, const std::string& dstDir,
                      std::vector<std::string>* saved, std::string* err, bool keepPath = false) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, zipBytes.data(), zipBytes.size(), 0)) {
        if (err) *err = "архив не читается";
        return false;
    }
    int n = (int)mz_zip_reader_get_num_files(&zip);
    for (int i = 0; i < n; i++) {
        mz_zip_archive_file_stat fi{};
        if (!mz_zip_reader_file_stat(&zip, i, &fi)) continue;
        if (fi.m_is_directory) continue;
        std::string name = fi.m_filename; // массив, не указатель
        std::string base = name;
        auto slash = base.find_last_of("/\\");
        if (slash != std::string::npos) base = base.substr(slash + 1);
        bool match = false;
        if (wantPrefix) {
            std::string lb = toLower(base);
            match = lb.rfind("sl", 0) == 0 && lb.size() > 3;
        } else if (keepPath && wantAnyOf.empty()) {
            match = true; // весь архив с подпапками (слой VODKA целиком)
        } else {
            for (auto& w : wantAnyOf)
                if (iequals(base, w)) match = true;
        }
        if (!match) continue;
        size_t sz = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
        if (!data) continue;
        std::string rel = keepPath ? name : base;
        for (auto& c : rel)
            if (c == '\\') c = '/';
        std::string out = dstDir + "/" + rel;
        if (rel.find('/') != std::string::npos)
            mkDir(pathToStr(strToPath(out).parent_path())); // подпапки архива
        bool ok = writeFileText(out, std::string((char*)data, sz), err);
        mz_free(data);
        if (ok) saved->push_back(rel);
    }
    mz_zip_reader_end(&zip);
    return true;
}

// ---------- NuGet ----------
bool nugetLatest(const std::string& pkg, std::string* ver, std::string* err) {
    std::string url = std::string(kNugetBase) + "/" + pkg + "/index.json";
    std::string body;
    if (!net::fetchText(url, &body, err)) return false;
    try {
        auto j = nlohmann::json::parse(body);
        std::string latest;
        for (auto& v : j.at("versions"))
            if (v.get<std::string>().find('-') == std::string::npos) latest = v.get<std::string>();
        if (latest.empty()) {
            if (err) *err = "нет стабильных версий " + pkg;
            return false;
        }
        *ver = latest;
        return true;
    } catch (const std::exception& e) {
        if (err) *err = std::string("индекс NuGet не разобран: ") + e.what();
        return false;
    }
}

bool nugetInstall(const std::string& pkg, const std::vector<std::string>& want,
                  const std::string& dir, net::Progress* pb, std::string* err,
                  std::vector<std::string>* saved) {
    std::string ver;
    if (!nugetLatest(pkg, &ver, err)) return false;
    if (pb) (*pb)(5, pkg + " " + ver + " — загрузка");
    std::string url =
        std::string(kNugetBase) + "/" + pkg + "/" + ver + "/" + pkg + "." + ver + ".nupkg";
    std::string tmp = dir + "/.pkg.nupkg";
    if (!net::download(url, tmp, pb, err)) return false;
    if (pb) (*pb)(90, "распаковка");
    std::vector<char> bytes;
    if (!readAllBytes(tmp, &bytes, err)) return false;
    std::remove(tmp.c_str());
    if (!zipExtractWanted(bytes, want, false, dir, saved, err)) return false;
    if (saved->empty()) {
        if (err) *err = "в пакете " + pkg + " не найдено нужного";
        return false;
    }
    if (pb) (*pb)(100, "готово");
    return true;
}

// ---------- NVIDIA NGX (dlss / dlssg) ----------
std::string ngxUrl(const char* feature, const char* ver, const char* payload) {
    return std::string(kNgxBase) + "/" + kNgxNS + "/models/" + feature + "/versions/" + ver +
           "/files/" + payload;
}

bool ngxInstall(const char* feature, const char* outName, const std::string& dir,
                net::Progress* pb, std::string* err, std::vector<std::string>* saved) {
    char payload[64];
    std::snprintf(payload, sizeof(payload), "160_%s.bin", kAppDLSS);
    std::string url = ngxUrl(feature, kPayloadVer, payload);
    if (pb) (*pb)(2, std::string(outName) + " — проверка SHA-256");
    std::string shaUrl, expected;
    net::fetchText(url + ".sha256", &expected, nullptr);
    expected = trim(expected);
    if (pb) (*pb)(5, std::string(outName) + " — загрузка");
    std::string tmp = dir + "/" + outName + ".part";
    std::string gotErr;
    if (!net::download(url, tmp, pb, &gotErr)) {
        // запасной канал
        url = ngxUrl(feature, "20318464", payload);
        net::fetchText(url + ".sha256", &expected, nullptr);
        expected = trim(expected);
        if (!net::download(url, tmp, pb, &gotErr)) {
            std::remove(tmp.c_str());
            if (err) *err = gotErr;
            return false;
        }
    }
    if (pb) (*pb)(80, std::string(outName) + " — проверка SHA-256");
    std::string got = sha256File(tmp, err);
    if (got.empty()) {
        std::remove(tmp.c_str());
        return false;
    }
    if (!expected.empty() && !iequals(got, expected)) {
        std::remove(tmp.c_str());
        if (err)
            *err = "SHA-256 не совпал для " + std::string(outName) + " — файл удалён";
        return false;
    }
    std::string finalPath = dir + "/" + outName;
    std::remove(finalPath.c_str());
    std::error_code ec;
    std::filesystem::rename(strToPath(tmp), strToPath(finalPath), ec);
    if (ec) {
        if (err) *err = "не переименовал файл: " + ec.message();
        return false;
    }
    if (pb) (*pb)(100, std::string("SHA-256 OK ") + got.substr(0, 12));
    saved->push_back(outName);
    return true;
}

// ---------- Streamline (3 части) ----------
bool slInstall(const std::string& dir, net::Progress* pb, std::string* err,
               std::vector<std::string>* saved) {
    std::vector<std::string> seen;
    std::string lastErr;
    for (const char* part : {"160", "170", "180"}) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s/%s/models/sl_sdk_0/versions/%s/files/%s_%s.zip",
                      kNgxBase, kNgxNS, kSlVer, part, kAppSL);
        if (pb) (*pb)(20, std::string("Streamline ") + part + " — загрузка");
        std::string tmp = dir + "/.sl-" + part + ".zip";
        if (!net::download(buf, tmp, pb, &lastErr)) {
            std::remove(tmp.c_str());
            continue;
        }
        std::vector<char> bytes;
        if (!readAllBytes(tmp, &bytes, &lastErr)) {
            std::remove(tmp.c_str());
            continue;
        }
        std::remove(tmp.c_str());
        std::vector<std::string> got;
        zipExtractWanted(bytes, {}, true, dir, &got, &lastErr);
        for (auto& g : got)
            if (std::find(seen.begin(), seen.end(), g) == seen.end()) seen.push_back(g);
    }
    if (seen.empty()) {
        if (err)
            *err = lastErr.empty() ? "не удалось получить файлы Streamline"
                                   : "Streamline: " + lastErr;
        return false;
    }
    saved->insert(saved->end(), seen.begin(), seen.end());
    if (pb) (*pb)(100, "готово");
    return true;
}

// ---------- ZIP-релизы (SDL, FSR) ----------
bool zipReleaseInstall(const char* url, const std::vector<std::string>& want,
                       const std::string& dir, net::Progress* pb, std::string* err,
                       std::vector<std::string>* saved) {
    if (pb) (*pb)(2, "загрузка архива");
    std::string tmp = dir + "/.pkg.zip";
    if (!net::download(url, tmp, pb, err)) {
        std::remove(tmp.c_str());
        return false;
    }
    if (pb) (*pb)(90, "распаковка");
    std::vector<char> bytes;
    if (!readAllBytes(tmp, &bytes, err)) return false;
    std::remove(tmp.c_str());
    if (!zipExtractWanted(bytes, want, false, dir, saved, err)) return false;
    if (saved->empty()) {
        if (err) *err = "в архиве не найдено: нужные dll";
        return false;
    }
    if (pb) (*pb)(100, "готово");
    return true;
}

// ---------- Слой VODKA: самостоятельность лаунчера ----------
// Официальный релиз GPLv3 (skuza): vodka.exe + shader-replace + LICENSE, пин SHA-256.
// Agility SDK — рядом с vodka.exe (требование слоя).
bool runnerInstall(const std::string& dir, net::Progress* pb, std::string* err,
                   std::vector<std::string>* saved) {
    if (!installed("agility", nullptr, nullptr)) {
        std::vector<std::string> ag;
        std::string aerr;
        if (pb) (*pb)(1, "Agility SDK — подготовка");
        if (!install("agility", pb, &aerr, &ag)) {
            if (err) *err = "Agility SDK: " + aerr;
            return false;
        }
    }
    if (pb) (*pb)(2, "загрузка слоя VODKA (25 МБ)");
    std::string tmp = dir + "/.vodka.zip";
    mkDir(dir);
    std::string derr;
    if (!net::download(kVodkaZip, tmp, pb, &derr)) {
        std::remove(tmp.c_str());
        if (pb) (*pb)(2, "GitHub недоступен — пробую зеркало gtahub");
        if (!net::download(kVodkaZip2, tmp, pb, err)) {
            std::remove(tmp.c_str());
            if (err && err->empty()) *err = derr;
            return false;
        }
    }
    if (pb) (*pb)(88, "проверка sha256");
    std::string h = sha256File(tmp, err);
    if (h != kVodkaSha) {
        std::remove(tmp.c_str());
        if (err) *err = "sha256 слоя не совпал — защита от подмены";
        return false;
    }
    std::vector<char> bytes;
    if (!readAllBytes(tmp, &bytes, err)) {
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(tmp.c_str());
    if (pb) (*pb)(92, "распаковка");
    if (!zipExtractWanted(bytes, {}, false, dir, saved, err, /*keepPath=*/true)) return false;
    if (!fileExists(dir + "/vodka.exe")) {
        if (err) *err = "в архиве нет vodka.exe";
        return false;
    }
    for (auto& f : listDirFiles(rtDir("agility")))
        copyFileTo(rtDir("agility") + "/" + f, dir + "/" + f, nullptr);
    if (pb) (*pb)(100, "готово");
    return true;
}

} // namespace

std::vector<Info> list() {
    return {
        {"agility", "Direct3D 12 Agility SDK", "NuGet, последняя стабильная"},
        {"dlss", "DLSS 5 Neural Rendering", "NGX 310.9.16, sha256"},
        {"dlssg", "DLSS Frame Generation", "NGX 310.9.16, sha256"},
        {"streamline", "NVIDIA Streamline", "NGX 2.14.16"},
        {"dstorage", "DirectStorage", "NuGet, последняя стабильная"},
        {"fsr", "AMD FidelityFX FSR 3", "SDK v2.0.0, signed bin"},
        {"sdl", "SDL3", "GitHub 3.4.22"},
        {"runner", "Слой VODKA (запуск игры)", "v0.8.1 · GPLv3 skuza · sha256"},
    };
}

bool installed(const std::string& id, std::vector<std::string>* files, int64_t* size) {
    auto fs2 = listDirFiles(rtDir(id));
    if (files) *files = fs2;
    if (size) {
        *size = 0;
        for (auto& f : fs2) *size += fileSize(rtDir(id) + "/" + f);
    }
    return !fs2.empty();
}

bool install(const std::string& id, net::Progress* pb, std::string* err,
             std::vector<std::string>* files) {
    std::string dir = rtDir(id);
    mkDir(dir);
    files->clear();
    if (id == "agility")
        return nugetInstall("microsoft.direct3d.d3d12",
                            {"D3D12Core.dll", "d3d12SDKLayers.dll"}, dir, pb, err, files);
    if (id == "dstorage")
        return nugetInstall("microsoft.direct3d.directstorage",
                            {"dstorage.dll", "dstoragecore.dll"}, dir, pb, err, files);
    if (id == "dlss") return ngxInstall("dlss", "nvngx_dlss.dll", dir, pb, err, files);
    if (id == "dlssg") return ngxInstall("dlssg", "nvngx_dlssg.dll", dir, pb, err, files);
    if (id == "streamline") return slInstall(dir, pb, err, files);
    if (id == "sdl") return zipReleaseInstall(kSdlZip, {"SDL3.dll"}, dir, pb, err, files);
    if (id == "fsr")
        return zipReleaseInstall(
            kFsrZip,
            {"amd_fidelityfx_upscaler_dx12.dll", "amd_fidelityfx_framegeneration_dx12.dll",
             "amd_fidelityfx_loader_dx12.dll"},
            dir, pb, err, files);
    if (id == "runner") return runnerInstall(dir, pb, err, files);
    if (err) *err = "неизвестный рантайм: " + id;
    return false;
}

int copyToGameDir(const std::string& gameDir, std::string* logmsg) {
    if (gameDir.empty() || !dirExists(gameDir)) return 0;
    static const char* kNames[] = {"nvngx_dlss.dll",   "nvngx_dlssg.dll",   "SDL3.dll",
                                  "dstorage.dll",     "dstoragecore.dll",  nullptr};
    int n = 0;
    std::string err;
    for (const char** p = kNames; *p; ++p) {
        for (auto& id : {"dlss", "dlssg", "sdl", "dstorage"}) {
            std::string src = rtDir(id) + "/" + *p;
            if (fileExists(src)) {
                if (copyFileTo(src, gameDir + "/" + *p, &err)) n++;
                break;
            }
        }
    }
    // sl.* и fidelityfx — по префиксу
    for (auto& id : {"streamline", "fsr"}) {
        for (auto& f : listDirFiles(rtDir(id))) {
            if (copyFileTo(rtDir(id) + "/" + f, gameDir + "/" + f, &err)) n++;
        }
    }
    if (logmsg) *logmsg = "в папку игры скопировано dll: " + std::to_string(n);
    return n;
}

} // namespace sg::rt
