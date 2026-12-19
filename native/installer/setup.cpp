// ПОХМЕЛЬЕ · установщик — полностью свой: Win32 GUI, пейлоад (zip) приклеен
// к хвосту exe (SFX), распаковка miniz, ярлыки ShellLink. Без внешних зависимостей.
// CLI (тест на любой ОС):  setup --extract <zip> <dst>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>
#include <commctrl.h>
#else
#include <sys/stat.h>
#endif
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "miniz.h"

// ---------------- пути (на Windows — wide, чтобы ставить куда угодно) ----------------
#ifdef _WIN32
static std::wstring wid(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static std::string utf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static bool mkdirs(const std::string& p) {
    std::wstring w = wid(p);
    std::wstring acc;
    for (size_t i = 0; i < w.size(); i++) {
        acc += w[i];
        if (w[i] == L'\\' || w[i] == L'/' || i + 1 == w.size()) {
            std::wstring d = acc;
            while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
            if (!d.empty() && d.back() != L':') CreateDirectoryW(d.c_str(), nullptr);
        }
    }
    return true;
}
static std::FILE* openW(const std::string& p, const char* mode) { return _wfopen(wid(p).c_str(), wid(mode).c_str()); }
#else
static bool mkdirs(const std::string& p) {
    std::string acc;
    for (size_t i = 0; i < p.size(); i++) {
        acc += p[i];
        if (p[i] == '/' || i + 1 == p.size()) {
            std::string d = acc;
            while (!d.empty() && d.back() == '/') d.pop_back();
            if (!d.empty()) mkdir(d.c_str(), 0755);
        }
    }
    return true;
}
static std::FILE* openW(const std::string& p, const char* mode) { return std::fopen(p.c_str(), mode); }
#endif

// ---------------- распаковка ----------------
// срезаем общий верхний каталог zip (SAMOGON-OT-BATI-v2.1.0/), чтобы файлы
// легли прямо в выбранную папку
static std::string stripTop(const std::vector<std::string>& names) {
    if (names.empty()) return "";
    auto slash = names[0].find('/');
    if (slash == std::string::npos || slash == 0) return "";
    std::string top = names[0].substr(0, slash + 1);
    for (auto& n : names)
        if (n.rfind(top, 0) != 0) return "";
    return top;
}

using PctFn = void (*)(int pct, const char* stage, void* ud);

static bool extractZipMem(const std::vector<char>& bytes, const std::string& dst,
                          PctFn pct, void* ud) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) return false;
    int n = (int)mz_zip_reader_get_num_files(&zip);
    std::vector<std::string> names;
    names.reserve(n);
    for (int i = 0; i < n; i++) {
        mz_zip_archive_file_stat fi{};
        if (!mz_zip_reader_file_stat(&zip, i, &fi)) continue;
        if (fi.m_is_directory) continue;
        names.push_back(fi.m_filename);
    }
    std::string top = stripTop(names);
    for (int i = 0; i < n; i++) {
        mz_zip_archive_file_stat fi{};
        if (!mz_zip_reader_file_stat(&zip, i, &fi)) continue;
        if (fi.m_is_directory) continue;
        std::string rel = fi.m_filename;
        if (!top.empty() && rel.rfind(top, 0) == 0) rel = rel.substr(top.size());
        for (auto& c : rel)
            if (c == '\\') c = '/';
        std::string out = dst + "/" + rel;
        auto slash = out.find_last_of('/');
        if (slash != std::string::npos) mkdirs(out.substr(0, slash));
        size_t sz = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
        if (!data) {
            mz_zip_reader_end(&zip);
            return false;
        }
        std::FILE* f = openW(out, "wb");
        if (!f) {
            mz_free(data);
            mz_zip_reader_end(&zip);
            return false;
        }
        fwrite(data, 1, sz, f);
        fclose(f);
        mz_free(data);
        if (pct && (i % 4 == 0 || i == n - 1))
            pct((int)((int64_t)(i + 1) * 100 / (n ? n : 1)), "распаковка файлов", ud);
    }
    mz_zip_reader_end(&zip);
    return true;
}

// ---------------- пейлоад в хвосте собственного exe ----------------
static const char kMagic[8] = {'P', 'O', 'H', 'M', 'E', 'L', 'E', '1'};

static bool readSelfPayload(std::vector<char>* out, std::string* err) {
#ifdef _WIN32
    wchar_t self[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::FILE* wf = _wfopen(self, L"rb");
    if (!wf) {
        if (err) *err = "не открыть свой exe";
        return false;
    }
    fseek(wf, 0, SEEK_END);
    int64_t sz = (int64_t)ftell(wf);
    if (sz < 32) {
        fclose(wf);
        if (err) *err = "exe слишком мал";
        return false;
    }
    fseek(wf, sz - 24, SEEK_SET);
    unsigned char tr[24];
    if (fread(tr, 1, 24, wf) != 24 || memcmp(tr + 16, kMagic, 8) != 0) {
        fclose(wf);
        if (err) *err = "пейлоад не найден (это Setup из релиза, не сборка)";
        return false;
    }
    uint64_t off = 0, len = 0;
    memcpy(&off, tr, 8);
    memcpy(&len, tr + 8, 8);
    if (off + len + 24 != (uint64_t)sz || len > (1ull << 31)) {
        fclose(wf);
        if (err) *err = "пейлоад повреждён";
        return false;
    }
    out->resize((size_t)len);
    fseek(wf, (long)off, SEEK_SET);
    if (fread(out->data(), 1, (size_t)len, wf) != (size_t)len) {
        fclose(wf);
        if (err) *err = "пейлоад не читается";
        return false;
    }
    fclose(wf);
    return true;
#else
    (void)out;
    if (err) *err = "пейлоад — только в Windows-сборке (тестируй --extract)";
    return false;
#endif
}

static bool readFileAll(const char* path, std::vector<char>* out, std::string* err) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) {
        if (err) *err = std::string("не открыть ") + path;
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    out->resize((size_t)sz);
    size_t rd = fread(out->data(), 1, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz) {
        if (err) *err = "прочитано не всё";
        return false;
    }
    return true;
}

static int runExtract(const char* zipPath, const char* dst) {
    std::vector<char> bytes;
    std::string err;
    if (!readFileAll(zipPath, &bytes, &err)) {
        std::fprintf(stderr, "ошибка: %s\n", err.c_str());
        return 1;
    }
    mkdirs(dst);
    if (!extractZipMem(bytes, dst, nullptr, nullptr)) {
        std::fprintf(stderr, "распаковка не удалась\n");
        return 1;
    }
    std::printf("ok: %s -> %s\n", zipPath, dst);
    return 0;
}

// ---------------- GUI (только Windows) ----------------
#ifdef _WIN32
namespace {
HINSTANCE g_inst;
HWND g_title, g_folder, g_browse, g_desk, g_start, g_install, g_prog, g_status, g_run, g_finish;
std::wstring g_dst = L"C:\\POHMELE";
std::vector<char> g_zip;
std::wstring g_installedExe;

int CALLBACK browseCb(HWND dlg, UINT msg, LPARAM, LPARAM data) {
    if (msg == BFFM_INITIALIZED) SendMessageW(dlg, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

void setPct(int pct, const char* stage, void*) {
    SendMessageW(g_prog, PBM_SETPOS, (WPARAM)pct, 0);
    SetWindowTextW(g_status, wid(stage).c_str());
}

std::wstring folderFromEdit() {
    wchar_t buf[512] = L"";
    GetWindowTextW(g_folder, buf, 512);
    std::wstring s = buf;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

std::wstring browseFolder(HWND owner) {
    wchar_t title[] = L"Где установить ПОХМЕЛЬЕ?";
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    bi.lpfn = browseCb;
    bi.lParam = (LPARAM)g_dst.c_str();
    PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi);
    if (!pid) return L"";
    wchar_t path[MAX_PATH] = L"";
    SHGetPathFromIDListW(pid, path);
    CoTaskMemFree(pid);
    return path;
}

void makeShortcut(const std::wstring& lnk, const std::wstring& target, const std::wstring& cwd) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                (void**)&sl)))
        return;
    sl->SetPath(target.c_str());
    sl->SetWorkingDirectory(cwd.c_str());
    sl->SetIconLocation(target.c_str(), 0);
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
        pf->Save(lnk.c_str(), TRUE);
        pf->Release();
    }
    sl->Release();
}

void showView(bool installed) {
    int sw = installed ? SW_HIDE : SW_SHOW;
    int fw = installed ? SW_SHOW : SW_HIDE;
    ShowWindow(g_folder, sw);
    ShowWindow(g_browse, sw);
    ShowWindow(g_desk, sw);
    ShowWindow(g_start, sw);
    ShowWindow(g_install, sw);
    ShowWindow(g_run, fw);
    ShowWindow(g_finish, fw);
}

void doInstall(HWND owner) {
    g_dst = folderFromEdit();
    if (g_dst.empty()) {
        SetWindowTextW(g_status, L"выбери папку");
        return;
    }
    EnableWindow(g_install, FALSE);
    SetWindowTextW(g_install, L"ИДЁТ УСТАНОВКА...");
    if (g_zip.empty()) {
        std::string err;
        if (!readSelfPayload(&g_zip, &err)) {
            SetWindowTextW(g_status, wid(err).c_str());
            EnableWindow(g_install, TRUE);
            SetWindowTextW(g_install, L"УСТАНОВИТЬ");
            return;
        }
    }
    mkdirs(utf8(g_dst));
    if (!extractZipMem(g_zip, utf8(g_dst), setPct, nullptr)) {
        SetWindowTextW(g_status, L"ошибка распаковки — проверь права на папку");
        EnableWindow(g_install, TRUE);
        SetWindowTextW(g_install, L"УСТАНОВИТЬ");
        return;
    }
    g_installedExe = g_dst + L"\\samogon-ot-bati.exe";
    wchar_t desk[MAX_PATH] = L"", start[MAX_PATH] = L"";
    SHGetFolderPathW(owner, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desk);
    SHGetFolderPathW(owner, CSIDL_PROGRAMS, nullptr, 0, start);
    if (SendMessageW(g_desk, BM_GETCHECK, 0, 0) == BST_CHECKED)
        makeShortcut(std::wstring(desk) + L"\\ПОХМЕЛЬЕ.lnk", g_installedExe, g_dst);
    if (SendMessageW(g_start, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        CreateDirectoryW((std::wstring(start) + L"\\ПОХМЕЛЬЕ").c_str(), nullptr);
        makeShortcut(std::wstring(start) + L"\\ПОХМЕЛЬЕ\\ПОХМЕЛЬЕ.lnk", g_installedExe, g_dst);
    }
    SetWindowTextW(g_status, (L"Готово! Установлено в " + g_dst).c_str());
    showView(true);
}

LRESULT CALLBACK wndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        HFONT bold = CreateFontW(-24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD st, int id, int x, int y,
                      int w, int h) {
            HWND hwn = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, h, wnd,
                                       (HMENU)(INT_PTR)id, g_inst, nullptr);
            SendMessageW(hwn, WM_SETFONT, (WPARAM)font, TRUE);
            return hwn;
        };
        g_title = mk(L"STATIC", L"ПОХМЕЛЬЕ — установщик", WS_CHILD, 0, 24, 16, 540, 36);
        SendMessageW(g_title, WM_SETFONT, (WPARAM)bold, TRUE);
        mk(L"STATIC",
           L"Игровой лаунчер со встроенным слоем VODKA. Портативно, без записи в реестр.",
           WS_CHILD, 0, 24, 56, 540, 36);
        mk(L"STATIC", L"Папка установки:", WS_CHILD, 0, 24, 104, 200, 20);
        g_folder = mk(L"EDIT", g_dst.c_str(), WS_BORDER | ES_AUTOHSCROLL | WS_CHILD, 101, 24,
                      126, 434, 26);
        g_browse = mk(L"BUTTON", L"Обзор...", WS_CHILD, 102, 466, 125, 98, 26);
        g_desk = mk(L"BUTTON", L"Ярлык на рабочем столе", WS_CHILD | BS_AUTOCHECKBOX, 103, 24,
                    166, 260, 24);
        SendMessageW(g_desk, BM_SETCHECK, BST_CHECKED, 0);
        g_start = mk(L"BUTTON", L"В меню «Пуск»", WS_CHILD | BS_AUTOCHECKBOX, 104, 300, 166, 200,
                     24);
        SendMessageW(g_start, BM_SETCHECK, BST_CHECKED, 0);
        g_install = mk(L"BUTTON", L"УСТАНОВИТЬ", WS_CHILD | BS_DEFPUSHBUTTON, 105, 24, 204, 540,
                       46);
        SendMessageW(g_install, WM_SETFONT, (WPARAM)bold, TRUE);
        g_prog = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE, 24, 266, 540,
                                 18, wnd, (HMENU)(INT_PTR)106, g_inst, nullptr);
        SendMessageW(g_prog, PBM_SETRANGE32, 0, 100);
        g_status = mk(L"STATIC", L"готов к установке", WS_CHILD, 0, 24, 294, 540, 24);
        g_run = mk(L"BUTTON", L"Запустить ПОХМЕЛЬЕ после закрытия", WS_CHILD | BS_AUTOCHECKBOX,
                   108, 24, 330, 360, 24);
        SendMessageW(g_run, BM_SETCHECK, BST_CHECKED, 0);
        g_finish = mk(L"BUTTON", L"ГОТОВО", WS_CHILD | BS_DEFPUSHBUTTON, 109, 396, 362, 168, 42);
        ShowWindow(g_run, SW_HIDE);
        ShowWindow(g_finish, SW_HIDE);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 102) {
            std::wstring p = browseFolder(wnd);
            if (!p.empty()) {
                g_dst = p;
                SetWindowTextW(g_folder, p.c_str());
            }
        } else if (id == 105) {
            doInstall(wnd);
        } else if (id == 109) {
            bool run = SendMessageW(g_run, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (run && !g_installedExe.empty()) {
                std::wstring cmd = L"\"" + g_installedExe + L"\"";
                STARTUPINFOW si{sizeof(si)};
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(g_installedExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                                   nullptr, g_dst.c_str(), &si, &pi)) {
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                }
            }
            PostQuitMessage(0);
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}
} // namespace

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargc >= 4 && wcscmp(wargv[1], L"--extract") == 0) {
        std::string z = utf8(wargv[2]), d = utf8(wargv[3]);
        LocalFree(wargv);
        return runExtract(z.c_str(), d.c_str());
    }
    LocalFree(wargv);
    g_inst = inst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PohmeleSetup";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowExW(0, L"PohmeleSetup", L"Установщик ПОХМЕЛЬЕ",
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                               CW_USEDEFAULT, CW_USEDEFAULT, 604, 458, nullptr, nullptr, inst,
                               nullptr);
    ShowWindow(wnd, SW_SHOW);
    UpdateWindow(wnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
#endif // _WIN32

#ifndef _WIN32
int main(int argc, char** argv) {
    if (argc >= 4 && std::strcmp(argv[1], "--extract") == 0)
        return runExtract(argv[2], argv[3]);
    std::fprintf(stderr,
                 "ПОХМЕЛЬЕ setup (linux-тест): setup --extract <zip> <dst>\n"
                 "GUI — только Windows-сборка (make setup-win)\n");
    return 2;
}
#endif
