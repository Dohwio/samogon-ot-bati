// ПОХМЕЛЬЕ · SDL3-оболочка: immediate-mode UI на SDL_Renderer
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h> // SDL_SetMainReady (SDL.h не включает его намеренно)

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#endif

#include "core.hpp"
#include "game.hpp"
#include "net.hpp"
#include "runtimes.hpp"
#include "sett.hpp"
#include "ui.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

namespace fs = std::filesystem;

namespace sg::ui {

namespace {

constexpr int W = 1280, H = 800;
constexpr int SIDEBAR = 208;
constexpr const char* VERSION = "2.5.0";

// палитра (батина золотая)
constexpr SDL_FColor C_BG{0.051f, 0.059f, 0.071f, 1};
constexpr SDL_FColor C_SIDE{0.071f, 0.078f, 0.090f, 1};
constexpr SDL_FColor C_PANEL{0.090f, 0.102f, 0.122f, 1};
constexpr SDL_FColor C_PANEL2{0.122f, 0.133f, 0.153f, 1};
constexpr SDL_FColor C_LINE{0.196f, 0.212f, 0.235f, 1};
constexpr SDL_FColor C_TEXT{0.910f, 0.902f, 0.890f, 1};
constexpr SDL_FColor C_DIM{0.545f, 0.569f, 0.604f, 1};
constexpr SDL_FColor C_GOLD{1.000f, 0.773f, 0.239f, 1};
constexpr SDL_FColor C_OK{0.239f, 0.863f, 0.518f, 1};
constexpr SDL_FColor C_ERR{1.000f, 0.322f, 0.322f, 1};
constexpr SDL_FColor C_WARN{1.000f, 0.702f, 0.000f, 1};
constexpr SDL_FColor C_ACC{0.176f, 0.196f, 0.235f, 1};

SDL_Window* g_win = nullptr;
SDL_Renderer* g_ren = nullptr;

// шрифт
constexpr int ATLAS = 1024;
constexpr int FIRST_CP = 32, N_CP = 1075; // ASCII + кириллица + ё
stbtt_bakedchar g_ch[N_CP];
SDL_Texture* g_fontTex = nullptr;
// экстра-глифы русской типографики: один непрерывный диапазон U+2010..U+2717
// (stb пакует каждый вызов с начала атласа — несколько вызовов перетирают друг друга)
constexpr int XP_ATLAS = 1024;
constexpr int XP_LO = 0x2010, XP_HI = 0x2717;
constexpr int XP_N = XP_HI - XP_LO + 1;
stbtt_bakedchar g_ch2[XP_N];
SDL_Texture* g_fontTex2 = nullptr;
inline bool xpIndex(uint32_t cp, int* out) {
    if (cp >= uint32_t(XP_LO) && cp <= uint32_t(XP_HI)) {
        *out = int(cp - XP_LO);
        return true;
    }
    return false;
}
float g_px = 16.0f;

// ввод
float g_mx = 0, g_my = 0;
bool g_down = false, g_click = false, g_clickRaw = false;
float g_wheel = 0;
int g_focus = 0; // 0 нет, 1 gameDir
// нативный выбор папки
std::string browseFolder() {
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    BROWSEINFOW bi{};
    bi.lpszTitle = L"Выбери папку с игрой";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    std::string out;
    if (pidl) {
        wchar_t buf[MAX_PATH] = {};
        SHGetPathFromIDListW(pidl, buf);
        out = utf8FromWide(buf);
        CoTaskMemFree(pidl);
    }
    CoUninitialize();
    return out;
#else
    return "";
#endif
}

struct Toast {
    std::string a, b;
    Uint64 until;
};
std::vector<Toast> g_toasts;

int g_tab = 0; // 0 игра,1 рантаймы,2 сейвы,3 моды,4 настройки,5 журнал

// состояние рантаймов UI
struct RtUi {
    std::atomic<int> pct{-1}; // -1 не начато
    std::mutex mu;
    std::string stage, err;
    std::vector<std::string> files;
    std::atomic<bool> busy{false};
};
RtUi g_rt[8]; // agility, dlss, dlssg, streamline, dstorage, fsr, sdl, runner
std::atomic<int> g_rtActive{-1};
std::atomic<bool> g_rtAll{false};
std::thread g_rtThread;
bool g_pendingLaunch = false; // слой качается — запуск сразу после готовности
void rtInstallOne(int i, bool alsoNext); // определение ниже (РАНТАЙМЫ)

// настройки (in-memory)
Config g_cfg;
bool g_dirty = false;
std::string g_launchErr;
std::string g_updateTo;   // есть новая версия на GitHub (под локом)
std::mutex g_upMu;
bool g_updateNew = false;

// ---------- v2.5.0: PC Setup, подготовка шейдеров, каталог, скачивание обновления ----------
game::HardwareInfo g_hw;
bool g_hwLoaded = false;
std::atomic<int> g_prepState{0}; //0 нет,1 идёт,2 ок,3 ошибка
std::string g_prepMsg;
std::mutex g_prepMu;
float g_setScroll = 0; // скролл каталога настроек
std::atomic<int> g_dlState{0}; //0 нет,1 качается,2 готово к установке,3 ошибка
std::atomic<long long> g_dlDone{0}, g_dlTotal{0};
std::string g_dlMsg;
std::mutex g_dlMu;
std::vector<sett::BackupInfo> g_backups;
bool g_backupsLoaded = false;
game::State g_gst;
std::vector<game::SaveSrc> g_saves;
int g_saveSel = -1;
float g_logScroll = 0;
int g_logScrollMax = 0;

// ============ низкоуровневая отрисовка ============

void setColor(const SDL_FColor& c, float mul = 1.f) {
    SDL_SetRenderDrawColor(g_ren, Uint8(c.r * 255 * mul), Uint8(c.g * 255 * mul),
                           Uint8(c.b * 255 * mul), Uint8(c.a * 255));
}
void fillRect(float x, float y, float w, float h, const SDL_FColor& c) {
    SDL_FRect r{x, y, w, h};
    setColor(c);
    SDL_RenderFillRect(g_ren, &r);
}
void frameRect(float x, float y, float w, float h, const SDL_FColor& c) {
    SDL_FRect r{x, y, w, h};
    setColor(c);
    SDL_RenderRect(g_ren, &r);
}
bool inside(float x, float y, float w, float h) {
    return g_mx >= x && g_mx < x + w && g_my >= y && g_my < y + h;
}

// UTF-8 -> вектор кодпоинтов
std::vector<uint32_t> u8cps(const std::string& s) {
    std::vector<uint32_t> v;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        int len = 1;
        if (c < 0x80) len = 1;
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = (c & 0x1F) << 6 | (s[i + 1] & 0x3F);
            len = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = (c & 0x0F) << 12 | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
            len = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = (c & 0x07) << 18 | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) |
                 (s[i + 3] & 0x3F);
            len = 4;
        }
        v.push_back(cp);
        i += size_t(len);
    }
    return v;
}

float textWidth(const std::string& s, float scale = 1.f) {
    float w = 0;
    for (uint32_t cp : u8cps(s)) {
        int xp;
        if (xpIndex(cp, &xp)) {
            w += g_ch2[xp].xadvance * scale;
            continue;
        }
        int idx = int(cp) - FIRST_CP;
        if (idx < 0 || idx >= N_CP) idx = int('?') - FIRST_CP;
        w += g_ch[idx].xadvance * scale;
    }
    return w;
}

void drawText(float x, float y, const std::string& s, const SDL_FColor& c, float scale = 1.f) {
    if (!g_fontTex) return; // без шрифта не рисуем — иначе сплошные блоки
    // y — верх строки; базовая линия ≈ y + 13*scale
    float penX = x, penY = y + 13.0f * scale;
    auto cps = u8cps(s);
    std::vector<SDL_Vertex> verts, verts2;
    verts.reserve(cps.size() * 6);
    for (uint32_t cp : cps) {
        int xp;
        bool extra = xpIndex(cp, &xp);
        stbtt_bakedchar* chset = extra ? g_ch2 : g_ch;
        int aw = extra ? XP_ATLAS : ATLAS;
        int idx;
        if (extra) idx = xp;
        else {
            idx = int(cp) - FIRST_CP;
            if (idx < 0 || idx >= N_CP) idx = int('?') - FIRST_CP;
        }
        stbtt_aligned_quad q;
        float sx = penX, sy = penY;
        stbtt_GetBakedQuad(chset, aw, aw, idx, &penX, &penY, &q, 1);
        if (scale != 1.f) {
            penX = sx + (penX - sx) * scale;
            penY = sy + (penY - sy) * scale;
        }
        SDL_FPoint p0{q.x0, q.y0}, p1{q.x1, q.y0}, p2{q.x1, q.y1}, p3{q.x0, q.y1};
        SDL_FPoint t0{q.s0, q.t0}, t1{q.s1, q.t0}, t2{q.s1, q.t1}, t3{q.s0, q.t1};
        if (scale != 1.f) {
            auto sc = [&](SDL_FPoint p) { return SDL_FPoint{sx + (p.x - sx) * scale, sy + (p.y - sy) * scale}; };
            p0 = sc(p0); p1 = sc(p1); p2 = sc(p2); p3 = sc(p3);
        }
        SDL_Vertex v[6] = {{p0, c, t0}, {p1, c, t1}, {p2, c, t2},
                           {p0, c, t0}, {p2, c, t2}, {p3, c, t3}};
        auto& dst = extra ? verts2 : verts;
        for (auto& vv : v) dst.push_back(vv);
    }
    if (!verts.empty())
        SDL_RenderGeometry(g_ren, g_fontTex, verts.data(), int(verts.size()), nullptr, 0);
    if (!verts2.empty() && g_fontTex2)
        SDL_RenderGeometry(g_ren, g_fontTex2, verts2.data(), int(verts2.size()), nullptr, 0);
}

// ============ дизайн-система: полигоны, иконки, пилюли ============
void drawPoly(const std::vector<SDL_FPoint>& pts, const SDL_FColor& c) {
    if (pts.size() < 3) return;
    std::vector<SDL_Vertex> v;
    v.reserve((pts.size() - 2) * 3);
    for (size_t i = 1; i + 1 < pts.size(); i++) {
        v.push_back({pts[0], c, {0, 0}});
        v.push_back({pts[i], c, {0, 0}});
        v.push_back({pts[i + 1], c, {0, 0}});
    }
    SDL_RenderGeometry(g_ren, nullptr, v.data(), int(v.size()), nullptr, 0);
}

void iconPlay(float x, float y, float s, const SDL_FColor& c) {
    drawPoly({{x + s * .15f, y}, {x + s * .9f, y + s * .5f}, {x + s * .15f, y + s}}, c);
}
void iconDown(float x, float y, float s, const SDL_FColor& c) {
    fillRect(x + s * .38f, y, s * .24f, s * .55f, c);
    drawPoly({{x + s * .1f, y + s * .5f}, {x + s * .9f, y + s * .5f}, {x + s * .5f, y + s}}, c);
}
void iconSave(float x, float y, float s, const SDL_FColor& c) {
    fillRect(x, y, s, s, c);
    fillRect(x + s * .55f, y + s * .1f, s * .3f, s * .38f, C_SIDE);
    fillRect(x + s * .16f, y + s * .6f, s * .68f, s * .3f, C_SIDE);
}
void iconMods(float x, float y, float s, const SDL_FColor& c) {
    fillRect(x, y, s * .55f, s * .55f, c);
    fillRect(x + s * .45f, y + s * .45f, s * .55f, s * .55f, c);
}
void iconGear(float x, float y, float s, const SDL_FColor& c) {
    const int T = 8;
    std::vector<SDL_FPoint> outer;
    float cx = x + s * .5f, cy = y + s * .5f, R = s * .5f;
    for (int i = 0; i < T * 2; i++) {
        float ang = float(i) * 3.14159265f / T;
        float r = (i % 2 == 0) ? R : R * .74f;
        outer.push_back({cx + std::cos(ang) * r, cy + std::sin(ang) * r});
    }
    drawPoly(outer, c);
    std::vector<SDL_FPoint> hole;
    for (int i = 0; i < 16; i++) {
        float ang = float(i) * 3.14159265f * 2.f / 16.f;
        hole.push_back({cx + std::cos(ang) * R * .3f, cy + std::sin(ang) * R * .3f});
    }
    drawPoly(hole, C_SIDE);
}
void iconLog(float x, float y, float s, const SDL_FColor& c) {
    fillRect(x, y, s, s * .18f, c);
    fillRect(x, y + s * .4f, s, s * .18f, c);
    fillRect(x, y + s * .8f, s * .65f, s * .18f, c);
}

// пилюля состояния: цветной бейдж справа в шапке
void pill(float x, float y, const std::string& text, const SDL_FColor& c) {
    float w = textWidth(text, 0.95f) + 30, h = 26;
    SDL_FColor bg = c;
    bg.a = 0.14f;
    fillRect(x, y, w, h, bg);
    fillRect(x, y, 3, h, c);
    drawText(x + 13, y + 5, text, c, 0.95f);
}

// ============ виджеты ============

void toast(const std::string& a, const std::string& b = "", Uint64 ms = 3500) {
    // дедупликация: одинаковые тосты обновляют срок, а не копятся стопкой
    for (auto& t : g_toasts) {
        if (t.a == a && t.b == b) {
            t.until = SDL_GetTicks() + ms;
            return;
        }
    }
    g_toasts.push_back({a, b, SDL_GetTicks() + ms});
    if (g_toasts.size() > 3) g_toasts.erase(g_toasts.begin());
}

// открыть папку в проводнике (кнопка «Открыть папку» в VODKA)
void openFolder(const std::string& p) {
    if (p.empty()) {
        toast("Папка не указана", "сначала выбери папку игры");
        return;
    }
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", wideFromUtf8(p).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    std::string cmd = "xdg-open '" + p + "' >/dev/null 2>&1 &";
    if (std::system(cmd.c_str()) != 0) toast("Не открылось", p);
#endif
}

bool button(float x, float y, float w, float h, const std::string& label, bool primary = false,
            bool danger = false, bool enabled = true) {
    bool hov = enabled && inside(x, y, w, h);
    SDL_FColor bg = primary ? C_GOLD : C_PANEL2;
    SDL_FColor fg = primary ? SDL_FColor{0.06f, 0.06f, 0.05f, 1} : C_TEXT;
    if (danger) {
        bg = C_ERR;
        fg = {1, 1, 1, 1};
    }
    if (!enabled) {
        bg = C_ACC;
        fg = C_DIM;
    } else if (hov) {
        bg.r = std::min(1.f, bg.r * 1.15f + 0.03f);
        bg.g = std::min(1.f, bg.g * 1.15f + 0.03f);
        bg.b = std::min(1.f, bg.b * 1.15f + 0.03f);
    }
    fillRect(x, y, w, h, bg);
    float tw = textWidth(label);
    drawText(x + (w - tw) / 2, y + (h - 16) / 2, label, fg);
    return enabled && hov && g_click;
}

bool checkbox(float x, float y, const std::string& label, bool* v) {
    const float box = 18;
    bool hov = inside(x, y, box + 10 + textWidth(label), box);
    fillRect(x, y, box, box, *v ? C_GOLD : C_PANEL2);
    if (*v) {
        drawText(x + 4, y + 1, "v", {0.06f, 0.06f, 0.05f, 1});
    }
    frameRect(x, y, box, box, hov ? C_GOLD : C_LINE);
    drawText(x + box + 10, y + 1, label, C_TEXT);
    if (hov && g_click) {
        *v = !*v;
        return true;
    }
    return false;
}

// combo: открывается вниз, список поверх всего
int g_openCombo = -1;
float g_ocX, g_ocY, g_ocW, g_ocHX, g_ocHY, g_ocHW;
int g_ocN = 0;
// оверлей открытого combo (рисуется ПОСЛЕ экрана — иначе следующие виджеты перекрывают)
int g_ocScroll = 0;
int g_ocIdxShow = -1;
std::vector<std::string> g_ocItems;
float g_ocBaseY = 0;
int g_ocMaxVis = 9;

void drawComboOverlay() {
    if (g_openCombo < 0 || g_ocItems.empty()) return;
    int n = int(g_ocItems.size());
    int vis = n < g_ocMaxVis ? n : g_ocMaxVis;
    int start = 0;
    if (n > vis) {
        start = g_ocScroll;
        if (start < 0) start = 0;
        if (start > n - vis) start = n - vis;
    }
    float iy = g_ocBaseY;
    for (int i = start; i < start + vis; i++) {
        bool ih = inside(g_ocX, iy, g_ocW, 28);
        fillRect(g_ocX, iy, g_ocW, 28, ih ? C_ACC : C_PANEL);
        if (i == g_ocIdxShow) fillRect(g_ocX, iy, 3, 28, C_GOLD);
        drawText(g_ocX + 10, iy + 6, g_ocItems[i], ih ? C_GOLD : C_TEXT);
        iy += 28;
    }
    if (n > vis) {
        // индикатор позиции
        float th = 60.f * vis / n;
        float ty = g_ocBaseY + (iy - g_ocBaseY - th) * (float(start) / (n - vis));
        fillRect(g_ocX + g_ocW - 5, g_ocBaseY, 3, iy - g_ocBaseY, C_SIDE);
        fillRect(g_ocX + g_ocW - 5, ty, 3, th, C_GOLD);
    }
}

bool combo(float x, float y, float w, const std::vector<std::string>& items, int* idx,
           int id, int maxVisible = 9) {
    bool hov = inside(x, y, w, 30);
    fillRect(x, y, w, 30, hov ? C_ACC : C_PANEL2);
    frameRect(x, y, w, 30, g_openCombo == id ? C_GOLD : C_LINE);
    std::string cur = (*idx >= 0 && *idx < int(items.size())) ? items[*idx] : "-";
    drawText(x + 10, y + 7, cur, C_TEXT);
    drawText(x + w - 18, y + 7, "v", C_DIM);
    bool clicked = hov && g_clickRaw;
    if (clicked) {
        if (g_openCombo == id) {
            g_openCombo = -1;
        } else {
            g_openCombo = id;
            g_ocX = x;
            g_ocY = y + 32;
            g_ocW = w;
            g_ocHX = x;
            g_ocHY = y;
            g_ocHW = w;
            g_ocN = int(items.size());
            g_ocScroll = 0;
            g_ocItems = items;
            g_ocMaxVis = maxVisible;
        }
    }
    if (g_openCombo == id) {
        g_ocIdxShow = *idx;
        int n = int(items.size());
        int vis = n < maxVisible ? n : maxVisible;
        // колесо — прокрутка списка (пока открыт)
        if (g_wheel != 0 && inside(g_ocX, g_ocY - 2, g_ocW, vis * 28 + 4)) {
            g_ocScroll -= int(g_wheel) * 2;
            if (g_ocScroll < 0) g_ocScroll = 0;
            if (g_ocScroll > n - vis) g_ocScroll = n - vis;
        }
        int start = 0;
        if (n > vis) {
            start = g_ocScroll;
            if (start < 0) start = 0;
            if (start > n - vis) start = n - vis;
        }
        // база: вниз, но не выходя за нижний край окна
        float base = g_ocY;
        if (base + vis * 28 > H - 4) base = float(H) - 4 - vis * 28;
        if (base < 4) base = 4;
        g_ocBaseY = base;
        float iy = base;
        for (int i = start; i < start + vis; i++) {
            bool ih = inside(g_ocX, iy, g_ocW, 28);
            fillRect(g_ocX, iy, g_ocW, 28, ih ? C_ACC : C_PANEL);
            if (i == *idx) fillRect(g_ocX, iy, 3, 28, C_GOLD);
            drawText(g_ocX + 10, iy + 6, items[i], ih ? C_GOLD : C_TEXT);
            if (ih && g_clickRaw) {
                *idx = i;
                g_openCombo = -1;
                g_ocItems.clear();
                return true;
            }
            iy += 28;
        }
    } else if (g_openCombo != id) {
        // ничего
    }
    return false;
}

bool slider(float x, float y, float w, float* v, float lo, float hi, const std::string& fmt,
            int id) {
    const float h = 6;
    float cy = y + 10;
    bool hovTrack = inside(x, cy - 10, w, 26);
    static int activeSlider = -1;
    bool changed = false;
    if (hovTrack && g_click) activeSlider = id;
    if (!g_down) activeSlider = -1;
    if (activeSlider == id) {
        float t = (g_mx - x) / w;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        float nv = lo + t * (hi - lo);
        if (nv != *v) {
            *v = nv;
            changed = true;
        }
    }
    fillRect(x, cy, w, h, C_ACC);
    float t = (*v - lo) / (hi - lo);
    fillRect(x, cy, w * t, h, C_GOLD);
    fillRect(x + w * t - 4, cy - 4, 8, h + 8, activeSlider == id ? SDL_FColor{1, 1, 1, 1} : C_GOLD);
    char buf[64];
    // простая подстановка %d / %g
    if (fmt.find("%d") != std::string::npos) {
        std::snprintf(buf, sizeof(buf), fmt.c_str(), int(*v));
    } else {
        std::snprintf(buf, sizeof(buf), fmt.c_str(), double(*v));
    }
    drawText(x + w + 14, cy - 6, buf, C_TEXT);
    return changed;
}

bool field(float x, float y, float w, std::string* s, int id) {
    bool focused = g_focus == id;
    fillRect(x, y, w, 32, C_PANEL2);
    frameRect(x, y, w, 32, focused ? C_GOLD : (inside(x, y, w, 32) ? C_DIM : C_LINE));
    std::string shown = *s;
    // обрезка слева под ширину
    float maxw = w - 16;
    while (!shown.empty() && textWidth(shown) > maxw) shown.erase(shown.begin());
    drawText(x + 8, y + 8, shown.empty() ? " " : shown, s->empty() ? C_DIM : C_TEXT);
    if (g_click && inside(x, y, w, 32)) {
        g_focus = id;
        SDL_StartTextInput(g_win);
        return false;
    }
    return false;
}

// иконка «Железо» (чип с ножками)
void iconChip(float x, float y, float s, const SDL_FColor& c) {
    float m = s * 0.26f;
    fillRect(x + m, y + m, s - 2 * m, s - 2 * m, c);
    fillRect(x + m + 2, y + m + 2, s - 2 * m - 4, s - 2 * m - 4, C_SIDE);
    fillRect(x + m + 4, y + m + 4, s - 2 * m - 8, s - 2 * m - 8, c);
    for (int i = 0; i < 3; i++) {
        float p = m + 2 + i * (s - 2 * m - 4) / 3.f;
        fillRect(x + p, y, 2, m, c);          // ножки сверху
        fillRect(x + p, y + s - m, 2, m, c);  // снизу
        fillRect(x, y + p, m, 2, c);          // слева
        fillRect(x + s - m, y + p, m, 2, c);  // справа
    }
}

// ============ экраны ============

void screenGame() {
    float x = SIDEBAR + 32, y = 36;
    g_gst = game::state();

    // кэш префлайта: пересчёт раз в2 с и сразу по «ПЕРЕВЕРИТЬ»/смене папки
    static game::Preflight g_pf;
    static Uint64 g_pfAt = 0;
    Uint64 nowt = SDL_GetTicks();
    if (g_pfAt == 0 || nowt - g_pfAt > 2000) {
        g_pf = game::preflight(g_cfg);
        g_pfAt = nowt;
    }
    int nOk = 0, nErr = 0, nWarn = 0;
    std::string firstBad;
    bool anyFix = false;
    for (auto& k : g_pf.checks) {
        if (k.st == game::Check::Ok) nOk++;
        else {
            if (k.st == game::Check::Warn) nWarn++;
            if (k.st == game::Check::Err) {
                nErr++;
                if (firstBad.empty()) firstBad = k.title + ": " + k.detail;
            }
            if (k.fixable) anyFix = true;
        }
    }

    // ——— шапка: заголовок + пилюля состояния ———
    drawText(x, y, "ИГРА", C_GOLD, 1.6f);
    bool run = g_gst.running;
    {
        std::string pt;
        SDL_FColor pc = C_OK;
        if (run) {
            pt = "ИГРА ИДЁТ";
            pc = C_OK;
        } else if (nErr) {
            pt = "ОШИБОК: " + std::to_string(nErr);
            pc = C_ERR;
        } else if (g_gst.hadExit) {
            pt = "КОД ВЫХОДА " + std::to_string(g_gst.lastExit);
            pc = g_gst.lastExit ? C_WARN : C_OK;
        } else {
            pt = nWarn ? "ГОТОВО С ОГОВОРКАМИ" : "ГОТОВО К ЗАПУСКУ";
            pc = nWarn ? C_WARN : C_OK;
        }
        pill(x + 968 - (textWidth(pt, 0.95f) + 30), y + 5, pt, pc);
    }
    y += 46;

    // ——— карточка: папка с игрой ———
    fillRect(x, y, 968, 104, C_PANEL);
    frameRect(x, y, 968, 104, C_LINE);
    drawText(x + 16, y + 10, "ПАПКА С ИГРОЙ", C_DIM);
    field(x + 16, y + 32, 776, &g_cfg.gameDir, 1);
    if (button(x + 808, y + 31, 144, 34, "Обзор...")) {
        std::string pp = browseFolder();
        if (!pp.empty()) {
            g_cfg.gameDir = pp;
            g_focus = 0;
            g_dirty = true;
            g_pfAt = 0; // новая папка — проверить сразу
            logLine(LogLevel::Info, "папка игры: " + pp);
        }
    }
    std::string perr;
    std::string target = game::pickExe(g_cfg.gameDir, g_cfg.exe, &perr);
    float sy = y + 74;
    if (!target.empty()) {
        fillRect(x + 16, sy + 3, 9, 9, C_OK);
        drawText(x + 33, sy, "exe: ", C_DIM);
        drawText(x + 33 + textWidth("exe: "), sy, pathToStr(strToPath(target).filename()), C_OK);
        std::string rEx;
        try {
            if (g_cfg.extra.contains("settings") && g_cfg.extra["settings"].is_object() &&
                g_cfg.extra["settings"].contains("runner") &&
                g_cfg.extra["settings"]["runner"].is_string())
                rEx = g_cfg.extra["settings"]["runner"].get<std::string>();
        } catch (...) {
        }
        std::string runner = game::resolveRunner(g_cfg.gameDir, rEx);
        bool have = !rEx.empty() || rt::installed("runner", nullptr, nullptr);
        std::string lbl = have ? game::runnerLabel(runner) : "слой скачается при запуске (25 МБ)";
        float lx = x + 440;
        fillRect(lx, sy + 3, 9, 9, have ? C_OK : C_ACC);
        drawText(lx + 17, sy, "запуск: ", C_DIM);
        drawText(lx + 17 + textWidth("запуск: "), sy, lbl, have ? C_OK : C_WARN);
    } else if (!g_cfg.gameDir.empty()) {
        fillRect(x + 16, sy + 3, 9, 9, C_ERR);
        drawText(x + 33, sy, perr, C_ERR);
    } else {
        fillRect(x + 16, sy + 3, 9, 9, C_ACC);
        drawText(x + 33, sy, "укажи папку с игрой — дальше всё автоматически", C_DIM);
    }
    y += 104 + 16;

    // ——— HERO: крупный статус слева, кнопка справа ———
    fillRect(x, y, 968, 92, C_PANEL);
    frameRect(x, y, 968, 92, C_LINE);
    fillRect(x, y, 4, 92, run ? C_OK : (nErr ? C_ERR : C_GOLD));
    if (run) {
        float a = 0.55f + 0.45f * std::sin(float(SDL_GetTicks()) / 300.f);
        SDL_FColor dot = C_OK;
        dot.a = a;
        fillRect(x + 24, y + 24, 14, 14, dot);
        drawText(x + 50, y + 15, "ИГРА ИДЁТ", C_OK, 1.5f);
        std::string l2 = "pid " + std::to_string(g_gst.pid) + " · " + g_gst.exe;
        bool badWin = !g_gst.hasWindow && g_gst.ageMs > 15000;
        l2 += g_gst.hasWindow ? " · окно найдено"
                              : (badWin ? " · ОКНО НЕ ПОЯВИЛОСЬ >15 с — launch.log"
                                        : " · окно: процесс стартует…");
        drawText(x + 50, y + 56, l2, badWin ? C_ERR : C_DIM);
    } else if (g_gst.hadExit) {
        std::string dec = decodeExit(g_gst.lastExit);
        drawText(x + 24, y + 15, "код выхода " + std::to_string(g_gst.lastExit),
                 dec.empty() ? C_WARN : C_ERR, 1.4f);
        std::string d2 = decodeExitFull(g_gst.lastExit);
        if (d2.empty()) d2 = dec.empty() ? "подробности — в launch.log ниже" : dec;
        drawText(x + 24, y + 56, d2, C_DIM);
    } else if (!g_launchErr.empty()) {
        drawText(x + 24, y + 17, g_launchErr, C_ERR, 1.2f);
        drawText(x + 24, y + 56, "смотри «ПРОВЕРКА» справа и журнал ниже", C_DIM);
    } else {
        drawText(x + 24, y + 15, "НЕ ЗАПУЩЕНА", C_TEXT, 1.5f);
        drawText(x + 24, y + 56,
                 nErr ? "есть ошибки проверки — кнопка справа расскажет какие"
                      : "настройки сохраняются сами · проверка пройдена — жми кнопку",
                 C_DIM);
    }

    // ——— кнопка запуска и весь флоу (сохранение, префлайт, слой) ———
    if (button(x + 968 - 324, y + 18, 300, 56, run ? "ОСТАНОВИТЬ ИГРУ" : "ЗАПУСТИТЬ ИГРУ",
               !run, run)) {
        if (run) {
            game::stop();
            logLine(LogLevel::Warn, "остановка по кнопке пользователя");
        } else {
            // конфиг на диск ДО запуска — launch() читает конфиг с диска
            std::string serr;
            if (!cfgSave(g_cfg, &serr))
                logLine(LogLevel::Warn, "автосейв перед запуском: " + serr);
            g_dirty = false;
            auto doLaunch = []() {
                std::string err;
                if (!game::launch(&err)) {
                    g_launchErr = err;
                    logLine(LogLevel::Err, "запуск: " + err);
                    toast("Запуск прерван", err);
                } else {
                    g_launchErr.clear();
                    toast("Запуск", "пошёл — батя смотрит");
                }
            };
            // САМОСТОЯТЕЛЬНОСТЬ: своего слоя нет — качаем свой VODKA, запуск сразу после
            std::string rEx;
            try {
                if (g_cfg.extra.contains("settings") && g_cfg.extra["settings"].is_object() &&
                    g_cfg.extra["settings"].contains("runner") &&
                    g_cfg.extra["settings"]["runner"].is_string())
                    rEx = g_cfg.extra["settings"]["runner"].get<std::string>();
            } catch (...) {
            }
            bool explicitRt = !rEx.empty() && fileExists(rEx);
            bool ourRt = rt::installed("runner", nullptr, nullptr);
            // префлайт: не бежим вслепую — проверка, авто-ремонт, и только потом старт
            bool blocked = false;
            {
                game::Preflight pf = game::preflight(g_cfg);
                if (!pf.ready) {
                    std::string firstErr;
                    bool allFixable = true;
                    for (auto& k : pf.checks) {
                        if (k.st != game::Check::Err) continue;
                        if (firstErr.empty()) firstErr = k.title + ": " + k.detail;
                        if (!k.fixable) allFixable = false;
                    }
                    if (allFixable) {
                        std::string rmsg;
                        if (game::autoRepair(&rmsg) && game::preflight(g_cfg).ready) {
                            toast("Авто-ремонт", rmsg);
                            logLine(LogLevel::Ok, "запуск после авто-ремонта: " + rmsg);
                        } else {
                            blocked = true;
                            g_launchErr = rmsg.empty() ? firstErr : rmsg;
                            logLine(LogLevel::Err, "запуск отменён: " + g_launchErr);
                            toast("Запуск отменён", g_launchErr);
                        }
                    } else {
                        blocked = true;
                        g_launchErr = firstErr;
                        logLine(LogLevel::Err, "запуск заблокирован проверкой: " + firstErr);
                        toast("Запуск заблокирован", firstErr);
                    }
                }
            }
            if (blocked) {
                // старт запрещён — причина в g_launchErr и журнале
            } else if (!explicitRt && !ourRt) {
                int rIdx = -1;
                auto lst = rt::list();
                for (int i = 0; i < int(lst.size()); i++)
                    if (lst[i].id == "runner") rIdx = i;
                if (rIdx >= 0) {
                    if (g_rtActive.load() >= 0 || g_rtAll.load()) {
                        g_pendingLaunch = true;
                        toast("Слой ещё качается", "запуск сразу после готовности");
                    } else {
                        if (g_rtThread.joinable()) g_rtThread.detach();
                        g_rtActive = rIdx; // до старта потока — поллинг не сорвётся
                        g_pendingLaunch = true;
                        g_rtThread = std::thread([rIdx] { rtInstallOne(rIdx, false); });
                        logLine(LogLevel::Info,
                                "слоя нет — качаю свой слой VODKA (25 МБ, GPLv3 skuza)");
                        toast("Слой VODKA", "качаю — запущу сразу после готовности");
                    }
                } else {
                    doLaunch(); // индекс не найден — обычный путь с фолбэками
                }
            } else {
                doLaunch();
            }
        }
    } // кнопка
    y += 92 + 16;

    // ——— две колонки: слева графика, справа проверка ———
    const float colL = 600, colR = 352, gap = 16;
    float gy = y;

    // ЛЕВО: графика-сетка 2×4
    fillRect(x, gy, colL, 260, C_PANEL);
    frameRect(x, gy, colL, 260, C_LINE);
    drawText(x + 16, gy + 10, "ГРАФИКА · применяется при следующем запуске (LARP_*)", C_DIM);
    if (!g_cfg.extra.contains("settings") || !g_cfg.extra["settings"].is_object())
        g_cfg.extra["settings"] = nlohmann::json::object();
    auto& S = g_cfg.extra["settings"];
    auto qcell = [&](float cx, float cy, float cw, const std::string& label,
                     const std::vector<std::string>& items, const char* key, const char* dflt,
                     int cid) {
        drawText(cx, cy, label, C_TEXT);
        std::string cur = S.contains(key) && S[key].is_string() ? S[key].get<std::string>() : dflt;
        bool found = false;
        for (auto& it : items)
            if (it == cur) found = true;
        if (!found) cur = dflt; // старые/чужие значения -> дефолт
        int idx = 0;
        for (int i = 0; i < int(items.size()); i++)
            if (items[i] == cur) idx = i;
        if (combo(cx, cy + 22, cw, items, &idx, cid)) {
            S[key] = items[idx];
            g_dirty = true;
        }
    };
    float c1 = x + 16, c2 = x + 300;
    float r0 = gy + 38, r1 = gy + 96, r2 = gy + 154, r3 = gy + 212;
    qcell(c1, r0, 270, "Апскейлер",
          {"DLSS 5 · Качество", "DLSS 5 · Баланс", "DLSS 5 · Производительность",
           "FSR 3 · Качество", "XeSS 3 · Качество", "Нативное разрешение"},
          "qUpscale", "DLSS 5 · Качество", 110);
    qcell(c2, r0, 270, "Генерация кадров (MFG)", {"Выкл", "2x", "3x", "4x"}, "qFgMul", "2x", 111);
    // разрешение — значения0/0.7/1.6 под подписями
    {
        drawText(c1, r1, "Разрешение", C_TEXT);
        std::vector<std::string> items = {"1920 x 1080", "2560 x 1440", "3840 x 2160"};
        std::vector<std::string> vals = {"0", "0.7", "1.6"};
        std::string cur =
            S.contains("qRes") && S["qRes"].is_string() ? S["qRes"].get<std::string>() : "0";
        int idx = 0;
        for (int i = 0; i < int(vals.size()); i++)
            if (vals[i] == cur) idx = i;
        if (combo(c1, r1 + 22, 270, items, &idx, 112)) {
            S["qRes"] = vals[idx];
            g_dirty = true;
        }
    }
    qcell(c2, r1, 270, "Лимит FPS", {"30", "60", "120", "Авто"}, "qCap", "60", 113);
    qcell(c1, r2, 270, "Режим окна", {"Авто", "Без окна", "Оконное"}, "qDisplay", "Авто", 114);
    qcell(c2, r2, 270, "HDR", {"Авто", "Выкл", "Вкл"}, "qHdr", "Авто", 115);
    qcell(c1, r3, 270, "NVIDIA Reflex", {"Авто", "Выкл", "On", "Boost"}, "qReflex", "Авто", 116);
    {
        drawText(c2, r3, "Рантаймы в папку игры", C_TEXT);
        bool copyRt = true;
        if (S.contains("copyRt") && S["copyRt"].is_boolean()) copyRt = S["copyRt"].get<bool>();
        if (checkbox(c2, r3 + 26, "DLSS/MFG-файлы рядом с exe", &copyRt)) {
            S["copyRt"] = copyRt;
            g_dirty = true;
        }
    }

    // ПРАВО: проверка
    float px = x + colL + gap;
    fillRect(px, gy, colR, 260, C_PANEL);
    frameRect(px, gy, colR, 260, C_LINE);
    drawText(px + 16, gy + 10, "ПРОВЕРКА", C_DIM);
    {
        std::string cnt = std::to_string(nOk) + "/" + std::to_string(int(g_pf.checks.size()));
        drawText(px + colR - 16 - textWidth(cnt), gy + 10, cnt,
                 nErr ? C_ERR : (nWarn ? C_WARN : C_OK));
    }
    if (!firstBad.empty()) {
        std::string s = "! " + firstBad;
        std::string trimmed = s;
        while (trimmed.size() > 6 && textWidth(trimmed + "…") > colR - 32) trimmed.pop_back();
        drawText(px + 16, gy + 34, trimmed + (trimmed.size() < s.size() ? "…" : ""), C_ERR);
    } else if (nWarn) {
        drawText(px + 16, gy + 34, "есть предупреждения — запуск разрешён", C_WARN);
    } else {
        drawText(px + 16, gy + 34, "всё готово к запуску", C_OK);
    }
    // чипы: 2 колонки × 4 ряда
    for (int i = 0; i < int(g_pf.checks.size()); i++) {
        auto& k = g_pf.checks[i];
        float cx = px + 16 + (i % 2) * 168;
        float cy = gy + 62 + (i / 2) * 26;
        SDL_FColor dc = k.st == game::Check::Ok ? C_OK
                        : k.st == game::Check::Warn ? C_WARN
                                                    : C_ERR;
        fillRect(cx, cy + 4, 9, 9, dc);
        drawText(cx + 15, cy, k.title, k.st == game::Check::Ok ? C_TEXT : dc, 0.95f);
    }
    if (button(px + 16, gy + 214, 100, 30, "ПЕРЕВЕРИТЬ")) g_pfAt = 0;
    if (button(px + 124, gy + 214, 100, 30, "ИСПРАВИТЬ", true, false, anyFix)) {
        std::string m;
        bool okr = game::autoRepair(&m);
        toast(okr ? "Авто-ремонт" : "Ремонт", m);
        g_pfAt = 0;
    }
    if (button(px + 232, gy + 214, 104, 30, "ОТЧЁТ")) {
        std::string path = instanceDir() + "/otchet.txt";
        if (writeFileText(path, game::systemReport(g_cfg)))
            toast("Отчёт создан", path);
        else
            toast("Ошибка", "отчёт не записался");
        g_pfAt = 0;
    }

    y = gy + 260 + 16;

    // ——— журнал запуска (терминал) ———
    drawText(x, y, "ЖУРНАЛ ЗАПУСКА", C_DIM);
    y += 22;
    fillRect(x, y, 968, 116, C_SIDE);
    frameRect(x, y, 968, 116, C_LINE);
    auto tail = logTail(4);
    float ly = y + 10;
    for (auto& [lv, msg] : tail) {
        SDL_FColor c = C_TEXT;
        if (lv == 1) c = C_OK;
        if (lv == 2) c = C_WARN;
        if (lv == 3) c = C_ERR;
        drawText(x + 14, ly, ">", C_GOLD);
        drawText(x + 30, ly, msg, c);
        ly += 24;
    }
    y += 116 + 14;

    // ——— подвал: пути одним мелким шрифтом ———
    drawText(x, y, "данные: " + dataRoot() + "   ·   рантаймы: " + runtimesRoot(), C_DIM, 0.9f);
}

void rtInstallOne(int i, bool alsoNext) {
    g_rt[i].busy = true;
    g_rt[i].pct = 0;
    g_rtActive = i;
    {
        std::lock_guard<std::mutex> lk(g_rt[i].mu);
        g_rt[i].stage = "подключение";
        g_rt[i].err.clear();
        g_rt[i].files.clear();
    }
    net::Progress pb = [&](int pct, const std::string& stage) {
        g_rt[i].pct = pct;
        std::lock_guard<std::mutex> lk(g_rt[i].mu);
        g_rt[i].stage = stage;
    };
    std::string err;
    std::vector<std::string> files;
    bool ok = rt::install(rt::list()[i].id, &pb, &err, &files);
    {
        std::lock_guard<std::mutex> lk(g_rt[i].mu);
        g_rt[i].err = ok ? "" : err;
        g_rt[i].files = files;
    }
    g_rt[i].busy = false;
    g_rt[i].pct = ok ? 100 : -2;
    logLine(ok ? LogLevel::Ok : LogLevel::Err,
            rt::list()[i].name + (ok ? ": установлено (" + std::to_string(files.size()) + " файлов)"
                                     : ": " + err));
    if (ok) toast("Рантайм установлен", rt::list()[i].name);
    else toast("Ошибка рантайма", err);
    if (alsoNext) {
        int n = int(rt::list().size());
        for (int k = 1; k <= n; k++) {
            int j = (i + k) % n;
            std::vector<std::string> f2;
            if (!rt::installed(rt::list()[j].id, &f2, nullptr)) {
                rtInstallOne(j, true);
                return;
            }
        }
        g_rtAll = false;
        g_rtActive = -1;
        toast("Все рантаймы", "установлены");
        return;
    }
    g_rtActive = -1;
}

void screenRuntimes() {
    float x = SIDEBAR + 32, y = 40;
    drawText(x, y, "РАНТАЙМЫ", C_GOLD, 1.6f);
    y += 40;
    drawText(x, y, "Реальные установщики: NVIDIA NGX, NuGet, GitHub · SHA-256 · папка: " +
                       runtimesRoot(),
             C_DIM, 0.92f);
    y += 30;
    auto list = rt::list();
    if (button(x + 818, y - 46, 190, 34, g_rtAll ? "Идёт установка..." : "Установить все",
               true, false, !g_rtAll && g_rtActive.load() < 0)) {
        g_rtAll = true;
        if (g_rtThread.joinable()) g_rtThread.detach();
        g_rtThread = std::thread([] { rtInstallOne(0, true); });
    }
    for (int i = 0; i < int(list.size()); i++) {
        fillRect(x, y, 1008, 64, C_PANEL);
        drawText(x + 16, y + 10, list[i].name, C_TEXT, 1.1f);
        drawText(x + 16, y + 34, list[i].version, C_DIM);
        std::vector<std::string> files;
        int64_t sz = 0;
        bool inst = rt::installed(list[i].id, &files, &sz);
        int pct = g_rt[i].pct.load();
        bool busy = g_rt[i].busy.load();
        if (busy) {
            std::string stage;
            {
                std::lock_guard<std::mutex> lk(g_rt[i].mu);
                stage = g_rt[i].stage;
            }
            drawText(x + 430, y + 10, stage, C_WARN);
            fillRect(x + 430, y + 36, 360, 8, C_ACC);
            int p = pct < 0 ? 0 : pct;
            fillRect(x + 430, y + 36, 360 * p / 100.f, 8, C_GOLD);
            char b[16];
            std::snprintf(b, sizeof(b), "%d%%", p);
            drawText(x + 800, y + 30, b, C_TEXT);
        } else if (pct == -2) {
            std::string err;
            {
                std::lock_guard<std::mutex> lk(g_rt[i].mu);
                err = g_rt[i].err;
            }
            drawText(x + 430, y + 10, "ошибка: " + err, C_ERR);
        } else if (inst) {
            drawText(x + 430, y + 10, "установлено · " + std::to_string(sz / 1048576) + "." +
                                           std::to_string((sz % 1048576) / 104858) + " МБ",
                     C_OK);
            drawText(x + 430, y + 32, files.empty() ? "" : files[0] +
                       (files.size() > 1 ? " +" + std::to_string(files.size() - 1) : ""),
                     C_DIM);
        } else {
            drawText(x + 430, y + 10, "не установлено", C_DIM);
        }
        bool anyBusy = g_rtActive.load() >= 0;
        if (button(x + 882, y + 14, 110, 36, inst ? "Проверить" : "Установить", !inst,
                   false, !busy && !anyBusy)) {
            if (inst) {
                logLine(LogLevel::Ok, list[i].name + ": " + std::to_string(files.size()) +
                                         " файлов, " + std::to_string(sz) + " байт — всё на месте");
                toast("Проверка", list[i].name + " в порядке");
            } else {
                if (g_rtThread.joinable()) g_rtThread.detach();
                g_rtThread = std::thread([i] { rtInstallOne(i, false); });
            }
        }
        y += 72;
    }
}

// ---------- мост q* <-> каталог VODKA (v.*) ----------
namespace {
std::string jGets(const nlohmann::json& S, const char* k, const char* dv) {
    if (!S.contains(k)) return dv;
    const auto& v = S[k];
    try {
        if (v.is_string()) return v.get<std::string>();
        if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
        if (v.is_number()) {
            double d = v.get<double>();
            if (d == double(int64_t(d))) return std::to_string(int64_t(d));
            return std::to_string(d);
        }
    } catch (...) {
    }
    return dv;
}
// значение каталога: v.* (задано в каталоге) либо производное от q*-виджетов
std::string legacyV(const nlohmann::json& S, const std::string& key) {
    auto g = [&](const char* k, const char* d) { return jGets(S, k, d); };
    if (key == "resolution") {
        std::string r = g("qRes", "0");
        return r == "0.7" ? "2560x1440" : (r == "1.6" ? "3840x2160" : "1920x1080");
    }
    if (key == "frame_rate") {
        std::string c = g("qCap", "60");
        return (c == "20" || c == "30" || c == "40" || c == "60" || c == "120") ? c : "";
    }
    if (key == "upscaler") {
        std::string u = g("qUpscale", "DLSS 5 · Качество");
        if (u.find("Нативн") != std::string::npos) return "off";
        if (u.find("FSR") != std::string::npos) return "fsr";
        if (u.find("XeSS") != std::string::npos) return "xess";
        return "dlss";
    }
    if (key == "upscaler_mode") {
        std::string u = g("qUpscale", "DLSS 5 · Качество");
        if (u.find("Нативн") != std::string::npos) return "";
        if (u.find("Баланс") != std::string::npos) return "balanced";
        if (u.find("Производ") != std::string::npos) return "performance";
        return "ultra quality";
    }
    if (key == "frame_generation") {
        std::string f = g("qFgMul", "2x");
        if (f == "2×") f = "2x";
        if (f == "3×") f = "3x";
        if (f == "4×") f = "4x";
        if (f == "Выкл" || f == "off" || f == "0") return "off";
        return (f == "2x" || f == "3x" || f == "4x") ? f : "";
    }
    if (key == "frame_generator") {
        std::string f = g("qFgMul", "2x");
        if (f == "Выкл" || f == "off" || f == "0") return "";
        return "dlss";
    }
    if (key == "display_mode") {
        std::string d = g("qDisplay", "");
        if (d == "Оконное" || d == "windowed") return "windowed";
        if (d == "Без окна" || d == "borderless") return "borderless";
        return "";
    }
    if (key == "hdr") {
        std::string h = g("qHdr", "");
        if (h == "Вкл" || h == "on") return "on";
        if (h == "Выкл" || h == "off") return "off";
        return "";
    }
    if (key == "reflex") {
        std::string r = g("qReflex", "");
        if (r == "On" || r == "on") return "on";
        if (r == "Boost" || r == "boost") return "boost";
        if (r == "Выкл" || r == "off") return "off";
        return "";
    }
    if (key == "texture_detail") {
        std::string t = g("qTex", "");
        if (t == "Полные" || t == "full") return "full";
        if (t == "−1 уровень" || t == "1 level down") return "1 level down";
        if (t == "−2 уровня" || t == "2 levels down") return "2 levels down";
        return "";
    }
    if (key == "rain_fix") return g("qRain", "true") == "true" ? "on" : "off";
    return "";
}
std::string catalogValue(const nlohmann::json& S, const std::string& key) {
    std::string v = sett::get(S, key);
    return v.empty() ? legacyV(S, key) : v;
}
// v.* -> q*-виджеты (после правки каталога, чтобы карточка «Игра» не врала)
void mirrorVToQ(nlohmann::json& S) {
    auto v = [&](const char* k) { return sett::get(S, k); };
    std::string r = v("resolution");
    if (!r.empty()) {
        if (r == "2560x1440" || r == "2560x1600" || r == "1664x936") S["qRes"] = "0.7";
        else if (r.rfind("3840", 0) == 0 || r == "3440x1440") S["qRes"] = "1.6";
        else S["qRes"] = "0";
    }
    std::string fr = v("frame_rate");
    if (!fr.empty())
        S["qCap"] = (fr == "30" || fr == "60" || fr == "120") ? fr : std::string("60");
    std::string up = v("upscaler");
    if (!up.empty()) {
        std::string um = v("upscaler_mode");
        std::string q;
        if (up == "off") q = "Нативное разрешение";
        else if (up == "fsr") q = "FSR 3 · Качество";
        else if (up == "xess") q = "XeSS 3 · Качество";
        else if (um == "balanced") q = "DLSS 5 · Баланс";
        else if (um == "performance") q = "DLSS 5 · Производительность";
        else q = "DLSS 5 · Качество";
        S["qUpscale"] = q;
    }
    std::string fg = v("frame_generation");
    if (!fg.empty()) S["qFgMul"] = (fg == "off") ? std::string("Выкл") : fg;
    std::string dm = v("display_mode");
    if (!dm.empty()) S["qDisplay"] = (dm == "windowed") ? "Оконное" : "Без окна";
    std::string hd = v("hdr");
    if (!hd.empty()) S["qHdr"] = (hd == "on") ? "Вкл" : "Выкл";
    std::string rf = v("reflex");
    if (!rf.empty())
        S["qReflex"] = (rf == "on") ? "On" : (rf == "boost" ? "Boost" : "Выкл");
    std::string tx = v("texture_detail");
    if (!tx.empty())
        S["qTex"] = (tx == "full") ? "Полные"
                   : (tx == "1 level down") ? "−1 уровень"
                   : (tx == "2 levels down") ? "−2 уровня"
                                             : "Авто";
    std::string rain = v("rain_fix");
    if (!rain.empty()) S["qRain"] = (rain == "on");
}
// q*-виджет изменился -> продублировать в каталог (только этот ключ)
void mirrorQToVKey(nlohmann::json& S, const char* qk) {
    static const std::pair<const char*, const char*> map[] = {
        {"qRes", "resolution"},        {"qCap", "frame_rate"},   {"qUpscale", "upscaler"},
        {"qFgMul", "frame_generation"},{"qDisplay", "display_mode"}, {"qHdr", "hdr"},
        {"qReflex", "reflex"},         {"qTex", "texture_detail"},{"qRain", "rain_fix"}};
    for (auto& [q, vk] : map) {
        if (std::strcmp(q, qk) != 0) continue;
        std::string val = legacyV(S, vk);
        // upscaler читает два ключа — ставим оба
        if (std::strcmp(vk, "upscaler") == 0) {
            sett::set(S, "upscaler", val);
            sett::set(S, "upscaler_mode", legacyV(S, "upscaler_mode"));
        } else if (std::strcmp(vk, "frame_generation") == 0) {
            sett::set(S, "frame_generation", val);
            sett::set(S, "frame_generator", legacyV(S, "frame_generator"));
        } else {
            sett::set(S, vk, val);
        }
        return;
    }
}
} // namespace

// подготовка шейдеров (неблокирующая: поток -> g_prepState/g_prepMsg)
void prepStart() {
    if (g_prepState == 1) return;
    g_prepState = 1;
    {
        std::lock_guard<std::mutex> lk(g_prepMu);
        g_prepMsg.clear();
    }
    std::thread([] {
        std::string rep, err;
        bool ok = game::prepareShaders(g_cfg, &rep, &err);
        {
            std::lock_guard<std::mutex> lk(g_prepMu);
            g_prepMsg = ok ? rep : err;
        }
        g_prepState = ok ? 2 : 3;
        logLine(ok ? LogLevel::Ok : LogLevel::Err,
                ok ? ("подготовка шейдеров: " + rep) : ("подготовка шейдеров: " + err));
    }).detach();
}

// скачать обновление с GitHub (Setup + SHA-256 проверка) -> g_dlState
void startUpdateDownload() {
    if (g_dlState == 1) return;
    std::string tag;
    {
        std::lock_guard<std::mutex> lk(g_upMu);
        tag = g_updateTo;
    }
    if (tag.empty()) return;
    g_dlState = 1;
    g_dlDone = 0;
    std::thread([tag] {
        auto fail = [](const std::string& m) {
            {
                std::lock_guard<std::mutex> lk(g_dlMu);
                g_dlMsg = m;
            }
            g_dlState = 3;
            logLine(LogLevel::Err, "обновление: " + m);
        };
        std::string j, err;
        if (!net::fetchText("https://api.github.com/repos/Dohwio/samogon-ot-bati/releases/latest",
                            &j, &err, 30))
            return fail("latest release: " + err);
        std::string setupUrl, sumsUrl, setupName;
        try {
            auto jj = nlohmann::json::parse(j);
            for (const auto& a : jj.value("assets", nlohmann::json::array())) {
                std::string n = a.value("name", ""), u = a.value("browser_download_url", "");
                if (n.rfind("POHMELE-Setup-", 0) == 0 && n.size() > 4 &&
                    n.substr(n.size() - 4) == ".exe") {
                    setupUrl = u;
                    setupName = n;
                }
                if (n.rfind("SHA256SUMS", 0) == 0) sumsUrl = u;
            }
        } catch (...) {
        }
        if (setupUrl.empty()) return fail("ассет Setup не найден в релизе " + tag);
        std::string dir = instanceDir() + "/downloads";
        mkDir(dir);
        std::string dst = dir + "/" + setupName;
        net::Progress pb = [](int pct, const std::string&) { g_dlDone = pct; };
        if (!net::download(setupUrl, dst, &pb, &err, 900)) return fail(err);
        // SHA-256 из релизного SHA256SUMS (если есть)
        if (!sumsUrl.empty()) {
            std::string sums, e2;
            if (net::fetchText(sumsUrl, &sums, &e2, 60)) {
                std::istringstream is(sums);
                std::string h, nm;
                bool matched = false, bad = false;
                while (is >> h >> nm) {
                    while (!nm.empty() && (nm[0] == '*' || nm[0] == '.' || nm[0] == '/'))
                        nm.erase(nm.begin());
                    if (nm == setupName) {
                        matched = true;
                        std::string real = sg::sha256File(dst, &e2);
                        if (!sg::iequals(real, h)) bad = true;
                        break;
                    }
                }
                if (matched && bad) return fail("SHA-256 не совпал — файл битый, не ставим");
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_dlMu);
            g_dlMsg = dst;
        }
        g_dlState = 2;
        logLine(LogLevel::Ok, "обновление скачано: " + dst);
    }).detach();
}

// запустить скачанный Setup и закрыть лаунчер (файлы exe заняты, пока мы живы)
void updateInstallAndQuit() {
    std::string dst;
    {
        std::lock_guard<std::mutex> lk(g_dlMu);
        dst = g_dlMsg;
    }
    if (dst.empty() || !fileExists(dst)) {
        toast("Ошибка", "файл обновления не найден — скачай заново");
        g_dlState = 0;
        return;
    }
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", wideFromUtf8(dst).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    logLine(LogLevel::Info, "запущен обновляльщик: " + dst + " — лаунчер закрывается");
    SDL_Event e{};
    e.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&e);
#else
    (void)dst;
    toast("Ошибка", "установка обновления — только на Windows");
#endif
}

// ============ ЖЕЛЕЗО (PC Setup, паритет VODKA pcsetup.rs) ============
void screenHardware() {
    float x = SIDEBAR + 32, y = 40;
    drawText(x, y, "ЖЕЛЕЗО", C_GOLD, 1.6f);
    y += 44;
    if (!g_hwLoaded) {
        g_hw = game::hwInfo();
        g_hwLoaded = true;
    }
    auto& h = g_hw;
    if (button(x, y, 230, 38, "ПРОВЕРИТЬ СНОВА")) {
        g_hw = game::hwInfo();
        toast("Железо", "данные обновлены");
    }
    drawText(x + 250, y + 8, "PC Setup · DXR · HAGS · подкачка · рекомендация по VRAM", C_DIM,
             0.95f);
    y += 52;

    // --- карточки: GPU / CPU / ОЗУ / драйвер ---
    {
        float cw = (W - x - 32 - 3 * 14) / 4.f;
        std::string vram = h.vramMb > 0 ? std::to_string(h.vramMb / 1024) + "." +
                                             std::to_string((h.vramMb % 1024) / 102) + " ГБ"
                                        : "н/д";
        std::string vend = h.vendor == 0x10DE   ? "NVIDIA"
                           : h.vendor == 0x1002 ? "AMD"
                           : h.vendor == 0x8086 ? "Intel"
                                                : "";
        struct Card {
            const char* t;
            std::string a, b;
        } cards[] = {
            {"ВИДЕОКАРТА", h.gpu.empty() ? "нет данных" : h.gpu,
             (h.gpu.empty() ? "" : vram + " · " + h.arch + (vend.empty() ? "" : " · " + vend))},
            {"ПРОЦЕССОР",
             h.cpu.size() > 30 ? h.cpu.substr(0, 29) + "..." : h.cpu,
             std::to_string(h.cores) + " потоков"},
            {"ОЗУ / СИСТЕМА", std::to_string(h.ramMb / 1024) + " ГБ ОЗУ", h.os},
            {"ДРАЙВЕР NVIDIA",
             h.nvidiaDriver.empty()
                 ? "не найден"
                 : (h.nvidiaDriver.size() > 30 ? h.nvidiaDriver.substr(0, 29) + "..."
                                               : h.nvidiaDriver),
             h.dxrTier < 0   ? "DXR: нет данных"
             : h.dxrTier == 0 ? "DXR: не поддерживается"
             : h.dxrTier >= 11 ? "DXR: 1.1+ — ок"
                               : "DXR: 1.0 — освещению нужен 1.1"},
        };
        for (int i = 0; i < 4; i++) {
            float cx0 = x + i * (cw + 14);
            fillRect(cx0, y, cw, 88, C_PANEL);
            fillRect(cx0, y, cw, 3, i == 0 ? C_GOLD : C_ACC);
            drawText(cx0 + 12, y + 12, cards[i].t, C_DIM, 0.85f);
            drawText(cx0 + 12, y + 34, cards[i].a, C_TEXT, 0.98f);
            drawText(cx0 + 12, y + 58, cards[i].b, C_DIM, 0.88f);
        }
        y += 102;
    }

    // --- чек-лист как в PC Setup у VODKA ---
    auto stRow = [&](const std::string& label, const std::string& val, const SDL_FColor& col,
                     float ry) {
        fillRect(x, ry, W - x - 32, 40, C_PANEL);
        drawText(x + 14, ry + 11, label, C_TEXT, 0.97f);
        drawText(x + 330, ry + 11, val, col, 0.95f);
    };
    //1) DXR
    {
        std::string t;
        SDL_FColor c = C_DIM;
        if (h.dxrTier < 0) t = "нет данных (не Windows или драйвер)";
        else if (h.dxrTier == 0) {
            t = "видеокарта без RT — освещению слоя нужен DXR 1.1";
            c = C_ERR;
        } else if (h.dxrTier >= 11) {
            t = "DXR 1.1 — всё ок";
            c = C_OK;
        } else {
            t = "DXR 1.0 — освещению нужен 1.1 (обнови драйвер)";
            c = C_WARN;
        }
        stRow("Лучевое трассирование (DXR)", t, c, y);
        y += 44;
    }
    //2) HAGS
    {
        std::string t;
        SDL_FColor c = C_DIM;
        if (h.hags == 1) {
            t = "включён (HAGS) — норм";
            c = C_OK;
        } else if (h.hags == 0) {
            t = "выключен — включите «Аппаратное ускорение GPU» в Windows";
            c = C_WARN;
        } else t = "неизвестно (старая Windows или виртуалка)";
        stRow("Аппаратное ускорение GPU (HAGS)", t, c, y);
        y += 44;
    }
    //3) подкачка
    {
        bool bad = h.pagefile.find("не найден") != std::string::npos;
        stRow("Файл подкачки", h.pagefile.empty() ? "нет данных" : h.pagefile,
              bad ? C_WARN : C_TEXT, y);
        y += 44;
    }
    //4) GPU-preference + фикс
    {
        std::string t;
        SDL_FColor c = C_DIM;
        if (h.gpuPref == 1) {
            t = "высокопроизводительный GPU назначён";
            c = C_OK;
        } else if (h.gpuPref == 0) {
            t = "назначен экономный GPU — переключите";
            c = C_WARN;
        } else t = "запись не найдена (Windows сама решит)";
        stRow("Приоритет GPU для игры", t, c, y);
        if (h.gpuPref != 1 &&
            button(x + W - x - 32 - 250, y + 4, 236, 32, "ВКЛ. МОЩНЫЙ GPU", false,
                   false, true)) {
            std::string exe = g_cfg.gameDir + "/" + g_cfg.exe;
            std::string err;
            if (game::setGpuPreference(exe, true, &err)) {
                g_hw = game::hwInfo();
                toast("GPU-preference", "высокопроизводительный режим включён");
            } else
                toast("Ошибка", err);
        }
        y += 44;
    }
    //5) AVX2
    {
        bool ok = game::cpuAvx2();
        stRow("AVX2 (требование слоя)", ok ? "есть — слой запустится" : "НЕТ — слой не стартует",
              ok ? C_OK : C_ERR, y);
        y += 44;
    }
    //6) рекомендация по VRAM (recommended_preset из VODKA)
    {
        double gb = h.vramMb > 0 ? h.vramMb / 1024.0 : 0;
        auto pr = sett::recommendedPreset(gb);
        std::string t;
        SDL_FColor c = C_OK;
        if (gb <= 0) {
            t = "VRAM не определён — рекомендация недоступна";
            c = C_DIM;
        } else if (!pr.constrained) {
            t = "для " + std::to_string(int(gb)) + " ГБ ограничений нет — можно всё";
        } else if (std::string(pr.texture) == "2 levels down") {
            t = "для " + std::to_string(int(gb)) +
                " ГБ: Series S + текстуры −2 (иначе чёрные/мыльные текстуры)";
            c = C_WARN;
        } else {
            t = "для " + std::to_string(int(gb)) + " ГБ: пресет Series S";
            c = C_WARN;
        }
        stRow("Рекомендация по VRAM", t, c, y);
        if (pr.constrained && gb > 0 &&
            button(x + W - x - 32 - 250, y + 4, 236, 32, "ПРИМЕНИТЬ РЕКОМЕНДАЦИЮ")) {
            if (!g_cfg.extra.contains("settings"))
                g_cfg.extra["settings"] = nlohmann::json::object();
            auto& S = g_cfg.extra["settings"];
            sett::set(S, "texture_detail", pr.texture);
            if (std::string(pr.texture) == "2 levels down") sett::set(S, "resolution", "1920x1080");
            mirrorVToQ(S);
            g_dirty = true;
            std::string ierr;
            sett::iniWrite(instanceDir(), S, &ierr);
            logLine(LogLevel::Ok, "рекомендация VRAM применена: texture=" +
                                      std::string(pr.texture) + " console=" + pr.console);
            toast("Применено", "текстуры и разрешение выставлены по VRAM");
        }
        y += 48;
    }
    // итог
    {
        bool ready = h.dxrTier >= 11 && h.hags == 1 && h.gpuPref == 1 && game::cpuAvx2();
        drawText(x, y, ready ? "Система готова: всё из чек-листа зелёное."
                             : "Есть жёлтые пункты — исправь, и запуск будет стабильнее.",
                 ready ? C_OK : C_WARN, 1.0f);
        y += 30;
        drawText(x, y, "Консоль слоя при запуске: " +
                           std::string(sett::recommendedPreset(
                                           h.vramMb > 0 ? h.vramMb / 1024.0 : 8.0)
                                           .console) +
                           " (выбирается автоматически по VRAM)",
                 C_DIM, 0.95f);
    }
}

void screenSettings() {
    float x = SIDEBAR + 32, y = 40;
    drawText(x, y, "НАСТРОЙКИ", C_GOLD, 1.6f);
    y += 44;
    if (!g_cfg.extra.contains("settings")) g_cfg.extra["settings"] = nlohmann::json::object();
    auto& S = g_cfg.extra["settings"];

    auto gets = [&](const char* k, const char* dv) -> std::string { return jGets(S, k, dv); };
    auto sets = [&](const char* k, const std::string& v) {
        S[k] = v;
        mirrorQToVKey(S, k);
        g_dirty = true;
    };
    auto setb = [&](const char* k, bool v) {
        S[k] = v;
        mirrorQToVKey(S, k);
        g_dirty = true;
    };
    auto getBool = [&](const char* k, bool dv) -> bool {
        if (!S.contains(k)) return dv;
        if (S[k].is_boolean()) return S[k].get<bool>();
        if (S[k].is_string()) return S[k].get<std::string>() == "true";
        return dv;
    };

    // ================= ЛЕВАЯ КОЛОНКА: быстрый профиль =================
    drawText(x, y, "Пресет графики", C_DIM);
    y += 22;
    {
        std::vector<std::string> items = {"3.1 · Низкий", "4.0 · Средний", "4.8 · Высокий",
                                          "5.6 · Ультра"};
        std::string cur = gets("qPreset", "4.8");
        int idx = cur == "3.1" ? 0 : (cur == "4.0" ? 1 : (cur == "5.6" ? 3 : 2));
        if (combo(x, y, 436, items, &idx, 101))
            sets("qPreset", std::vector<std::string>{"3.1", "4.0", "4.8", "5.6"}[idx]);
    }
    y += 44;
    drawText(x, y, "Разрешение", C_DIM);
    y += 22;
    {
        std::vector<std::string> items = {"1920 x 1080", "2560 x 1440", "3840 x 2160"};
        std::string cur = gets("qRes", "0");
        int idx = cur == "0.7" ? 1 : (cur == "1.6" ? 2 : 0);
        if (combo(x, y, 436, items, &idx, 102))
            sets("qRes", std::vector<std::string>{"0", "0.7", "1.6"}[idx]);
    }
    y += 44;
    drawText(x, y, "Апскейлер", C_DIM);
    y += 22;
    {
        std::vector<std::string> items = {"DLSS 5 · Качество", "DLSS 5 · Баланс",
                                          "DLSS 5 · Производительность", "FSR 3 · Качество",
                                          "XeSS 3 · Качество", "Нативное разрешение"};
        std::string cur = gets("qUpscale", "DLSS 5 · Качество");
        int idx = 0;
        for (int i = 0; i < int(items.size()); i++)
            if (items[i] == cur) idx = i;
        if (combo(x, y, 436, items, &idx, 103)) sets("qUpscale", items[idx]);
    }
    y += 44;
    drawText(x, y, "Лимит FPS", C_DIM);
    y += 22;
    {
        std::vector<std::string> items = {"30", "60", "120", "Авто"};
        std::string cur = gets("qCap", "60");
        int idx = 3;
        for (int i = 0; i < int(items.size()); i++)
            if (items[i] == cur) idx = i;
        if (combo(x, y, 436, items, &idx, 104)) sets("qCap", items[idx]);
    }
    y += 44;
    drawText(x, y, "Генерация кадров (MFG)", C_DIM);
    y += 22;
    {
        std::vector<std::string> items = {"Выкл", "2x", "3x", "4x"};
        std::string cur = gets("qFgMul", "2x");
        if (cur == "2×") cur = "2x";
        if (cur == "3×") cur = "3x";
        if (cur == "4×") cur = "4x";
        int idx = 1;
        for (int i = 0; i < int(items.size()); i++)
            if (items[i] == cur) idx = i;
        if (combo(x, y, 436, items, &idx, 105)) sets("qFgMul", items[idx]);
    }
    y += 50;

    bool v;
    v = getBool("qRt", false);
    if (checkbox(x, y, "Ray Tracing (RT)", &v)) setb("qRt", v);
    y += 30;
    v = getBool("qRain", true);
    if (checkbox(x, y, "Rain Fix (чинит мокрые пресеты погоды)", &v)) setb("qRain", v);
    y += 30;
    v = getBool("gfxPreload", true);
    if (checkbox(x, y, "Предзагрузка геометрии (против поп-ина на SATA SSD)", &v))
        setb("gfxPreload", v);
    y += 30;
    v = getBool("gfxVsync", false);
    if (checkbox(x, y, "V-Sync", &v)) setb("gfxVsync", v);
    y += 30;
    v = getBool("copyRt", true);
    if (checkbox(x, y, "Копировать рантаймы в папку игры", &v)) setb("copyRt", v);
    y += 46;

    // кнопки: сохранить (конфиг + settings.ini), профиль, подготовка шейдеров
    if (button(x, y, 210, 42, "СОХРАНИТЬ", true)) {
        std::string err;
        if (cfgSave(g_cfg, &err)) {
            std::string ierr;
            if (sett::iniWrite(instanceDir(), S, &ierr)) {
                g_dirty = false;
                logLine(LogLevel::Ok, "настройки сохранены + " + sett::iniPath(instanceDir()));
                toast("Сохранено", "config.json + settings.ini записаны");
            } else {
                logLine(LogLevel::Warn, "settings.ini: " + ierr);
                toast("Сохранено", "config.json записан, ini: " + ierr);
            }
        } else {
            logLine(LogLevel::Err, "сохранение: " + err);
            toast("Ошибка", err);
        }
    }
    if (button(x + 224, y, 212, 42, "ПРОФИЛЬ RTX 3050")) {
        auto d = defaultSettings3050();
        for (auto& [k, val] : d.items()) S[k] = val;
        S["copyRt"] = getBool("copyRt", true);
        mirrorVToQ(S);
        g_dirty = true;
        logLine(LogLevel::Ok, "профиль RTX 3050 применён: 1080p, DLSS Q, MFG 2x, cap 60, без RT");
        toast("Профиль 3050", "стабильный режим применён");
    }
    y += 52;
    int ps = g_prepState.load();
    std::string plabel =
        ps == 1 ? "ПОДГОТОВКА ШЕЙДЕРОВ — ИДЁТ..." : "ПОДГОТОВКА ШЕЙДЕРОВ (--prepare-mode)";
    if (button(x, y, 436, 42, plabel, false, false, ps != 1)) prepStart();
    y += 48;
    if (ps != 0) {
        std::string msg;
        {
            std::lock_guard<std::mutex> lk(g_prepMu);
            msg = g_prepMsg;
        }
        drawText(x, y, (ps == 2 ? "Готово: " : ps == 3 ? "Ошибка: " : "Идёт... ") + msg,
                 ps == 2 ? C_OK : (ps == 3 ? C_ERR : C_DIM), 0.95f);
    }
    y += 24;
    drawText(x, y, g_dirty ? "есть несохранённые изменения" : "всё сохранено",
             g_dirty ? C_WARN : C_DIM, 0.95f);

    // ================= ПРАВАЯ КОЛОНКА: каталог VODKA =================
    float cx = x + 470;
    float cw = W - cx - 32;
    float cy = 84;
    drawText(cx, cy, "КАТАЛОГ VODKA · " + std::to_string(sett::catalog().size()) + " НАСТРОЕК",
             C_GOLD, 1.05f);
    float vy = cy + 28;
    float vh = 486;
    fillRect(cx, vy, cw, vh, C_SIDE);
    frameRect(cx, vy, cw, vh, C_LINE);

    struct R {
        int kind; //0 группа,1 настройка
        const char* t;   // группа
        const char* key; // ключ каталога
    };
    static const R rows[] = {
        {0, "ОСНОВНЫЕ", nullptr},
        {1, nullptr, "resolution"},
        {1, nullptr, "display_mode"},
        {1, nullptr, "frame_rate"},
        {1, nullptr, "upscaler"},
        {1, nullptr, "upscaler_mode"},
        {1, nullptr, "frame_generation"},
        {1, nullptr, "frame_generator"},
        {1, nullptr, "texture_detail"},
        {1, nullptr, "draw_scale"},
        {1, nullptr, "scaling_mode"},
        {0, "HDR", nullptr},
        {1, nullptr, "hdr"},
        {1, nullptr, "hdr_peak_brightness"},
        {1, nullptr, "hdr_black_level"},
        {1, nullptr, "hdr_brightness"},
        {1, nullptr, "hdr_paper_white"},
        {0, "КАРТИНКА", nullptr},
        {1, nullptr, "gamma"},
        {1, nullptr, "taa"},
        {1, nullptr, "sync_interval"},
        {1, nullptr, "motion_blur"},
        {1, nullptr, "motion_blur_scale"},
        {1, nullptr, "motion_blur_limit"},
        {1, nullptr, "neural_rendering"},
        {1, nullptr, "neural_rendering_scale"},
        {1, nullptr, "ray_reconstruction"},
        {1, nullptr, "upscaler_sharpening"},
        {1, nullptr, "upscaler_sharpener"},
        {0, "ЭФФЕКТЫ (ЭКСП.)", nullptr},
        {1, nullptr, "depth_of_field"},
        {1, nullptr, "vignette"},
        {1, nullptr, "aim_vignette"},
        {1, nullptr, "dark_edges"},
        {1, nullptr, "heat_haze"},
        {1, nullptr, "first_person"},
        {1, nullptr, "first_person_fov"},
        {0, "ПРОИЗВОДИТЕЛЬНОСТЬ", nullptr},
        {1, nullptr, "crowd_density"},
        {1, nullptr, "traffic_density"},
        {1, nullptr, "perf_alerts"},
        {1, nullptr, "panel_scale"},
        {1, nullptr, "rain_fix"},
        {0, "REFLEX", nullptr},
        {1, nullptr, "reflex"},
        {1, nullptr, "frame_warp"},
        {1, nullptr, "frame_warp_reach"},
        {0, "ГЕЙМПАД", nullptr},
        {1, nullptr, "left_stick_sensitivity"},
        {1, nullptr, "left_stick_curve"},
        {1, nullptr, "right_stick_sensitivity"},
        {1, nullptr, "right_stick_curve"},
    };
    const int nRows = int(sizeof(rows) / sizeof(rows[0]));
    float content = 0;
    for (int i = 0; i < nRows; i++) content += rows[i].kind == 0 ? 26.f : 34.f;
    float maxScroll = content - vh;
    if (maxScroll < 0) maxScroll = 0;
    if (g_openCombo < 0 && g_wheel != 0 && inside(cx, vy, cw, vh)) {
        g_setScroll -= g_wheel * 66;
        if (g_setScroll < 0) g_setScroll = 0;
        if (g_setScroll > maxScroll) g_setScroll = maxScroll;
    }
    float ry = vy + 6 - g_setScroll;
    int comboSeq = 0;
    for (int i = 0; i < nRows; i++) {
        float h = rows[i].kind == 0 ? 26.f : 34.f;
        bool vis = ry + h > vy + 2 && ry + h <= vy + vh;
        if (rows[i].kind == 0) {
            if (vis) {
                drawText(cx + 12, ry + 4, rows[i].t, C_GOLD, 0.92f);
                fillRect(cx + 12, ry + 20, cw - 60, 1, C_LINE);
            }
        } else if (vis) {
            const sett::Def* def = sett::find(rows[i].key);
            if (def) {
                drawText(cx + 12, ry + 8, def->label, C_TEXT, 0.92f);
                std::vector<std::string> items = sett::comboItems(*def);
                items.insert(items.begin(), "по умолчанию");
                std::string cur = catalogValue(S, def->key);
                int idx = 0;
                if (!cur.empty()) {
                    idx = sett::choiceIndex(*def, cur) + 1; //0 = «по умолчанию»
                    if (idx == 0) idx = 0;                 // не из списка -> default
                }
                int id = 600 + comboSeq;
                if (combo(cx + 268, ry, cw - 286, items, &idx, id, 8)) {
                    std::string nv = (idx <= 0) ? std::string("") : items[idx];
                    sett::set(S, def->key, nv);
                    mirrorVToQ(S);
                    g_dirty = true;
                }
            }
        }
        ry += h;
        comboSeq++;
    }
    // скроллбар
    if (maxScroll > 0) {
        float trackH = vh - 8;
        fillRect(cx + cw - 7, vy + 4, 4, trackH, C_SIDE);
        float th = trackH * vh / content;
        if (th < 24) th = 24;
        float ty = vy + 4 + (trackH - th) * (g_setScroll / maxScroll);
        fillRect(cx + cw - 7, ty, 4, th, C_GOLD);
    }
    // слайдеры «до мелочей» под каталогом (наши gfx*-ключи профиля)
    float sy = vy + vh + 10;
    {
        auto getS = [&](const char* k, const char* dv) { return jGets(S, k, dv); };
        float fv = std::stof(getS("gfxTexPool", "2048"));
        if (slider(cx, sy, 76, &fv, 512, 4096, "%d", 211)) {
            S["gfxTexPool"] = std::to_string(int(fv / 256) * 256);
            g_dirty = true;
        }
        drawText(cx + 150, sy + 4, "Пул текстур", C_DIM, 0.88f);
        fv = std::stof(getS("gfxTraffic", "40"));
        if (slider(cx + 300, sy, 66, &fv, 0, 100, "%d%%", 212)) {
            S["gfxTraffic"] = std::to_string(int(fv));
            g_dirty = true;
        }
        drawText(cx + 430, sy + 4, "Трафик", C_DIM, 0.88f);
    }
    sy += 36;
    {
        auto getS = [&](const char* k, const char* dv) { return jGets(S, k, dv); };
        float fv = std::stof(getS("gfxPop", "45"));
        if (slider(cx, sy, 76, &fv, 0, 100, "%d%%", 213)) {
            S["gfxPop"] = std::to_string(int(fv));
            g_dirty = true;
        }
        drawText(cx + 150, sy + 4, "Население", C_DIM, 0.88f);
        fv = std::stof(getS("gfxAniso", "8"));
        if (slider(cx + 300, sy, 66, &fv, 0, 16, "%dx", 214)) {
            S["gfxAniso"] = std::to_string(int(fv));
            g_dirty = true;
        }
        drawText(cx + 430, sy + 4, "Анизотропия", C_DIM, 0.88f);
    }
    sy += 36;
    {
        auto getS = [&](const char* k, const char* dv) { return jGets(S, k, dv); };
        float fv = std::stof(getS("qBright", "50"));
        if (slider(cx, sy, 76, &fv, 0, 100, "%d", 215)) {
            S["qBright"] = std::to_string(int(fv));
            g_dirty = true;
        }
        drawText(cx + 150, sy + 4, "Яркость", C_DIM, 0.88f);
        drawText(cx + 300, sy + 4, "изменения — при следующем запуске", C_DIM, 0.85f);
    }
}

void screenSaves() {
    float x = SIDEBAR + 32, y = 40;
    drawText(x, y, "СОХРАНЕНИЯ", C_GOLD, 1.6f);
    y += 40;
    drawText(x, y, "Активные сейвы слоя · бэкапы в формате VODKA · импорт из других копий", C_DIM);
    y += 30;
    if (!g_backupsLoaded) {
        g_backups = sett::backupList(instanceDir());
        g_backupsLoaded = true;
    }

    if (button(x, y, 260, 38, "НАЙТИ СЕЙВЫ")) {
        g_saves = game::scanSaves(g_cfg.gameDir);
        g_saveSel = -1;
        logLine(LogLevel::Info, "найдено мест с сейвами: " + std::to_string(g_saves.size()));
        toast("Поиск завершён", std::to_string(g_saves.size()) + " мест найдено");
    }
    if (button(x + 280, y, 330, 38, "ВЕРНУТЬ ИМПОРТИРОВАННОЕ В ИГРУ")) {
        std::string err;
        if (game::restoreToGame(&err)) toast("Готово", "сейвы возвращены");
        else toast("Нечего возвращать", err);
    }
    if (button(W - 32 - 300, y, 300, 38, "ИМПОРТ ИЗ ПАКЕТОВ VODKA")) {
        auto srcs = game::scanSaves(g_cfg.gameDir);
        if (srcs.empty()) {
            toast("Нечего бэкапить", "пакетные копии не найдены");
        } else {
            std::string bdir = dataRoot() + "/backups/" + std::to_string(std::time(nullptr));
            std::error_code ec;
            fs::create_directories(strToPath(bdir), ec);
            int ok = 0;
            for (auto& sc : srcs) {
                std::string nm;
                for (char c : sc.label)
                    nm += (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_')
                              ? c
                              : '_';
                fs::copy(strToPath(sc.path), strToPath(bdir + "/" + nm),
                         fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                if (!ec) ok++;
            }
            logLine(LogLevel::Ok, "бэкап пакетов: " + std::to_string(ok) + " мест → " + bdir);
            toast("Бэкап готов", std::to_string(ok) + " мест сохранено");
        }
    }
    y += 54;

    // ===== ЛЕВО: активные сейвы слоя + бэкапы (VODKA: <data>/7952987A/...) =====
    float pw = 600;
    fillRect(x, y, pw, 268, C_PANEL);
    drawText(x + 14, y + 12, "АКТИВНЫЕ СЕЙВЫ СЛОЯ", C_GOLD, 0.95f);
    drawText(x + 14, y + 32, sett::gameDataDir(instanceDir()) + "/saves", C_DIM, 0.85f);
    if (button(x + 14, y + 54, 280, 34, "СОЗДАТЬ БЭКАП (VODKA-ФОРМАТ)", true)) {
        std::string err;
        if (sett::backupCreate(instanceDir(), "manual", &err)) {
            g_backups = sett::backupList(instanceDir());
            logLine(LogLevel::Ok, "бэкап сейвов создан (saves-backup-v1)");
            toast("Бэкап готов", "слот сохранён рядом с активными сейвами");
        } else {
            toast("Нечего бэкапить", err);
        }
    }
    if (button(x + 308, y + 54, 150, 34, "ОБНОВИТЬ")) {
        g_backups = sett::backupList(instanceDir());
    }
    float ly = y + 100;
    if (g_backups.empty()) {
        drawText(x + 14, ly, "Бэкапов пока нет — лаунчер создаёт их", C_DIM, 0.92f);
        drawText(x + 14, ly + 20, "автоматически перед каждым запуском игры.", C_DIM, 0.92f);
    }
    for (size_t i = 0; i < g_backups.size() && i < 4; i++) {
        const auto& b = g_backups[i];
        fillRect(x + 10, ly, pw - 20, 36, C_SIDE);
        fillRect(x + 10, ly, 3, 36, C_GOLD);
        std::time_t t = std::time_t(b.created / 1000000000ull);
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        char when[32];
        std::strftime(when, sizeof(when), "%d.%m.%Y %H:%M", &tmv);
        drawText(x + 24, ly + 9, std::string(when) + "  ·  " +
                                     (b.reason.empty() ? std::string("бэкап") : b.reason),
                 C_TEXT, 0.92f);
        if (button(x + pw - 150, ly + 4, 130, 28, "ВОССТАНОВИТЬ")) {
            std::string err;
            if (sett::backupRestore(instanceDir(), b.id, &err)) {
                logLine(LogLevel::Ok, "сейвы восстановлены из " + b.id);
                toast("Восстановлено", b.id);
            } else
                toast("Ошибка", err);
        }
        ly += 42;
    }

    // ===== ПРАВО: импорт из найденных копий =====
    float rx = x + pw + 20;
    float rw = W - rx - 32;
    fillRect(rx, y, rw, 268, C_PANEL);
    drawText(rx + 14, y + 12, "ИМПОРТ ИЗ ДРУГИХ КОПИЙ", C_GOLD, 0.95f);
    if (g_saves.empty()) {
        drawText(rx + 14, y + 44, "Пока ничего не искали. Нажми «НАЙТИ СЕЙВЫ» —", C_DIM, 0.92f);
        drawText(rx + 14, y + 66, "лаунчер обсмотрит AppData, Documents и папку игры.",
                 C_DIM, 0.92f);
    }
    float iy = y + 40;
    for (int i = 0; i < int(g_saves.size()); i++) {
        if (iy > y + 200) break; // максимум4 строки
        bool sel = i == g_saveSel;
        bool hov = inside(rx + 10, iy, rw - 20, 44);
        fillRect(rx + 10, iy, rw - 20, 44, sel ? C_ACC : (hov ? C_PANEL2 : C_SIDE));
        if (sel) fillRect(rx + 10, iy, 4, 44, C_GOLD);
        drawText(rx + 24, iy + 4, g_saves[i].label, C_TEXT, 0.95f);
        drawText(rx + 24, iy + 24, g_saves[i].path, C_DIM, 0.82f);
        drawText(rx + rw - 90, iy + 14, std::to_string(g_saves[i].files) + " файл.", C_GOLD,
                 0.9f);
        if (hov && g_click) g_saveSel = i;
        iy += 48;
    }
    if (g_saveSel >= 0 && g_saveSel < int(g_saves.size())) {
        if (button(rx + 14, y + 226, 260, 32, "ИМПОРТ В ЛАУНЧЕР", true)) {
            std::string err;
            if (game::importSave(g_saves[g_saveSel], &err)) {
                toast("Импортировано", g_saves[g_saveSel].label);
                g_backupsLoaded = false;
            } else
                toast("Ошибка импорта", err);
        }
    }

    y += 284;
    auto imported = game::importedList();
    drawText(x, y, "Импортировано в лаунчер: " + std::to_string(imported.size()) + " набор(ов)",
             C_DIM);
    if (!imported.empty()) {
        std::string line;
        for (size_t i = 0; i < imported.size() && i < 5; i++) line += imported[i] + "   ";
        drawText(x, y + 22, line, C_TEXT, 0.95f);
    }
    drawText(x, y + 50,
             "Авто-бэкап «launch» создаётся перед каждым стартом игры (как в VODKA).",
             C_DIM, 0.9f);
}

// ============ МОДЫ (как Mods в VODKA) ============

std::vector<std::pair<std::string, uint64_t>> g_mods; // имя, размер
bool g_modsDirty = true;

void modsScan() {
    g_mods.clear();
    if (g_cfg.gameDir.empty() || !fs::exists(strToPath(g_cfg.gameDir))) return;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(strToPath(g_cfg.gameDir), ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string ext = pathToStr(e.path().extension());
        for (auto& c : ext) c = char(tolower((unsigned char)c));
        if (ext == ".dll" || ext == ".asi")
            g_mods.emplace_back(pathToStr(e.path().filename()), uint64_t(e.file_size(ec)));
    }
    std::sort(g_mods.begin(), g_mods.end());
}

void screenMods() {
    float x = SIDEBAR + 32, y = 40;
    drawText(x, y, "МОДЫ", C_GOLD, 1.6f);
    y += 44;
    drawText(x, y, "Моды (.dll / .asi) кладутся в папку игры рядом с exe — как в VODKA", C_DIM);
    y += 34;
    if (button(x, y, 260, 38, "ОТКРЫТЬ ПАПКУ ИГРЫ")) openFolder(g_cfg.gameDir);
    if (button(x + 280, y, 220, 38, "ОБНОВИТЬ СПИСОК")) g_modsDirty = true;
    if (!g_cfg.gameDir.empty())
        drawText(x + 530, y + 10, g_cfg.gameDir, C_DIM);
    y += 56;
    if (g_modsDirty) {
        modsScan();
        g_modsDirty = false;
    }
    fillRect(x, y, 968, 480, C_PANEL);
    if (g_cfg.gameDir.empty()) {
        drawText(x + 20, y + 20, "Папка игры не указана — вернись на вкладку ИГРА.", C_DIM);
    } else if (g_mods.empty()) {
        drawText(x + 20, y + 20, "Модов нет. Скопируй .dll / .asi в папку игры и нажми", C_DIM);
        drawText(x + 20, y + 44, "«ОБНОВИТЬ СПИСОК».", C_DIM);
    } else {
        float ly = y + 10;
        int shown = 0;
        for (auto& [name, sz] : g_mods) {
            if (shown >= 9) break;
            bool asi = name.size() > 4 && name.compare(name.size() - 4, 4, ".asi") == 0;
            fillRect(x + 10, ly, 948, 44, C_SIDE);
            fillRect(x + 10, ly, 4, 44, asi ? C_GOLD : C_ACC);
            drawText(x + 28, ly + 6, name, C_TEXT, 1.1f);
            drawText(x + 28, ly + 26, std::to_string(sz / 1048576) + "." +
                                          std::to_string((sz % 1048576) / 104858) + " МБ",
                     C_DIM);
            drawText(x + 700, ly + 14, asi ? "ASI-мод" : "библиотека", asi ? C_GOLD : C_DIM);
            ly += 50;
            shown++;
        }
        if (int(g_mods.size()) > shown)
            drawText(x + 20, ly + 6,
                     "и ещё " + std::to_string(int(g_mods.size()) - shown) + " файл(ов)...",
                     C_DIM);
    }
}

void screenLog() {
    float x = SIDEBAR + 32, y = 40;
    drawText(x, y, "ЖУРНАЛ", C_GOLD, 1.6f);
    y += 40;
    fillRect(x, y, 1008, 640, C_PANEL);
    auto all = logTail(120);
    float ly = y + 12 - g_logScroll;
    g_logScrollMax = int(all.size()) * 20 - 610;
    if (g_logScrollMax < 0) g_logScrollMax = 0;
    for (auto& [lv, msg] : all) {
        if (ly > y - 20 && ly < y + 630) {
            SDL_FColor c = C_TEXT;
            if (lv == 1) c = C_OK;
            if (lv == 2) c = C_WARN;
            if (lv == 3) c = C_ERR;
            static const char* tags[] = {" ", "+", "!", "x"};
            drawText(x + 14, ly, std::string(tags[lv]) + " " + msg, c);
        }
        ly += 20;
    }
    drawText(x + 14, y + 646, "колесо мыши — прокрутка · лог: " + logFilePath(), C_DIM);
}

void drawToasts() {
    float y = 70;
    Uint64 now = SDL_GetTicks();
    for (auto it = g_toasts.begin(); it != g_toasts.end();) {
        if (it->until < now) {
            it = g_toasts.erase(it);
            continue;
        }
        float w = std::max(textWidth(it->a), textWidth(it->b)) + 44;
        float x = W - w - 24;
        fillRect(x, y, w, it->b.empty() ? 40 : 62, C_PANEL2);
        frameRect(x, y, w, it->b.empty() ? 40 : 62, C_GOLD);
        drawText(x + 16, y + 10, it->a, C_GOLD, 1.1f);
        if (!it->b.empty()) drawText(x + 16, y + 34, it->b, C_TEXT);
        y += 72;
        ++it;
    }
}

// ============ шрифт ============

bool initFont() {
    std::string fontPath = exeDir() + "/DejaVuSans.ttf";
    std::string bytes;
    if (!readFileText(fontPath, &bytes, nullptr)) {
        logLine(LogLevel::Err, "нет шрифта DejaVuSans.ttf рядом с exe");
        return false;
    }
    static std::vector<unsigned char> buf(bytes.begin(), bytes.end());
    stbtt_fontinfo font;
    if (!stbtt_InitFont(&font, buf.data(), stbtt_GetFontOffsetForIndex(buf.data(), 0))) {
        logLine(LogLevel::Err, "шрифт не распознан");
        return false;
    }
    std::vector<unsigned char> atlas(size_t(ATLAS) * ATLAS, 0);
    stbtt_BakeFontBitmap(buf.data(), 0, g_px, atlas.data(), ATLAS, ATLAS, FIRST_CP, N_CP, g_ch);
    // RGBA: белый + альфа
    std::vector<unsigned char> rgba(size_t(ATLAS) * ATLAS * 4);
    for (size_t i = 0; i < atlas.size(); i++) {
        rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = atlas[i];
    }
    g_fontTex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, ATLAS,
                                  ATLAS);
    if (!g_fontTex) return false;
    SDL_SetTextureBlendMode(g_fontTex, SDL_BLENDMODE_BLEND);
    SDL_UpdateTexture(g_fontTex, nullptr, rgba.data(), ATLAS * 4);

    // второй атлас: экстра-глифы (– — … ≥ ✓) одним непрерывным запеком
    {
        std::vector<unsigned char> at2(size_t(XP_ATLAS) * XP_ATLAS, 0);
        int baked = stbtt_BakeFontBitmap(buf.data(), 0, g_px, at2.data(), XP_ATLAS, XP_ATLAS,
                                         XP_LO, XP_N, g_ch2);
        // stb возвращает отрицательное «сколько влезло» — это норма; важно, что критические
        // глифы на месте: — (2014), ≥ (2265), … (2026), ✓ (2713)
        auto ok = [&](uint32_t cp) {
            auto& g = g_ch2[cp - XP_LO];
            return g.x1 > g.x0;
        };
        if (baked == 0 || !ok(0x2014) || !ok(0x2026) || !ok(0x2265) || !ok(0x2713))
            logLine(LogLevel::Err, "экстра-атлас: критические глифы не запеклись — типографика сломается");
        std::vector<unsigned char> rgba2(at2.size() * 4);
        for (size_t i = 0; i < at2.size(); i++) {
            rgba2[i * 4] = rgba2[i * 4 + 1] = rgba2[i * 4 + 2] = 255;
            rgba2[i * 4 + 3] = at2[i];
        }
        g_fontTex2 = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                       XP_ATLAS, XP_ATLAS);
        if (g_fontTex2) {
            SDL_SetTextureBlendMode(g_fontTex2, SDL_BLENDMODE_BLEND);
            SDL_UpdateTexture(g_fontTex2, nullptr, rgba2.data(), XP_ATLAS * 4);
        }
    }
    return true;
}

// ============ главный цикл ============

// Пробник шрифта: рендер эталонных строк в BMP (SG_FONT_PROBE=1)
static int fontProbe() {
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(g_ren, &w, &h);
    SDL_SetRenderDrawColor(g_ren, 10, 10, 14, 255);
    SDL_RenderClear(g_ren);
    drawText(24, 24, "ПОХМЕЛЬЕ", C_GOLD, 1.5f);
    drawText(24, 52, "OT BATI", C_GOLD, 1.5f);
    drawText(24, 82, "v2.0.0", C_DIM);
    const char* tabs[] = {"ИГРА", "РАНТАЙМЫ", "НАСТРОЙКИ", "СОХРАНЕНИЯ", "ЖУРНАЛ"};
    for (int i = 0; i < 5; i++) drawText(28, 130 + i * 52, tabs[i], C_GOLD, 1.05f);
    drawText(24, 430, "ЗАПУСТИТЬ ИГРУ — настройки до мелочей", C_TEXT, 1.2f);
    drawText(24, 470, "ЁёЙйЦцЩщЪъЫыЬь · № «ёлка»", C_TEXT, 1.0f);
    drawText(24, 510, "Папка с игрой: Обзор... MFG 2x DLSS", C_DIM, 1.0f);

    // диагностика
    std::printf("width: ПОХМЕЛЬЕ(1.5)=%.1f  ЗАПУСТИТЬ(1.2)=%.1f  ЖУРНАЛ(1.05)=%.1f\n",
                textWidth("ПОХМЕЛЬЕ", 1.5f), textWidth("ЗАПУСТИТЬ ИГРУ — настройки до мелочей", 1.2f),
                textWidth("ЖУРНАЛ", 1.05f));
    auto dump = [](const char* nm, uint32_t cp) {
        int idx = int(cp) - FIRST_CP;
        stbtt_bakedchar& c = g_ch[idx];
        std::printf("  %-3s U+%04X idx=%d box=(%d,%d)-(%d,%d) adv=%.2f\n", nm, cp, idx, c.x0, c.y0,
                    c.x1, c.y1, c.xadvance);
    };
    dump("S", 'S'); dump("A", 'A'); dump("M", 'M'); dump("G", 'G');
    dump("I", 0x418); dump("ZH", 0x416); dump("ZL", 0x417); dump("yo", 0x451);

    // свежая перепечка атласа в BMP для визуального контроля
    {
        std::string fp = exeDir() + "/DejaVuSans.ttf";
        std::string fbytes;
        if (readFileText(fp, &fbytes, nullptr)) {
            std::vector<unsigned char> fbuf(fbytes.begin(), fbytes.end());
            std::vector<unsigned char> at(size_t(ATLAS) * ATLAS, 0);
            stbtt_BakeFontBitmap(fbuf.data(), 0, g_px, at.data(), ATLAS, ATLAS, FIRST_CP, N_CP, g_ch);
            SDL_Surface* as = SDL_CreateSurface(ATLAS, ATLAS, SDL_PIXELFORMAT_RGBA32);
            if (as) {
                for (int y = 0; y < ATLAS; y++)
                    for (int x = 0; x < ATLAS; x++) {
                        unsigned char v = at[size_t(y) * ATLAS + x];
                        Uint32* p = (Uint32*)((Uint8*)as->pixels + y * as->pitch) + x;
                        *p = 0xFF000000u | (Uint32(v) << 16) | (Uint32(v) << 8) | v;
                    }
                SDL_SaveBMP(as, "fontatlas.bmp");
                SDL_DestroySurface(as);
                std::printf("атлас перепечён: fontatlas.bmp\n");
            }
        }
    }

    SDL_Surface* s = SDL_RenderReadPixels(g_ren, nullptr);
    if (!s) {
        std::fprintf(stderr, "readpixels: %s\n", SDL_GetError());
        return 2;
    }
    const char* out = "fontprobe.bmp";
    if (SDL_SaveBMP(s, out) != 0) std::fprintf(stderr, "save bmp: %s\n", SDL_GetError());
    std::printf("probe сохранён: %s (%dx%d)\n", out, s->w, s->h);
    SDL_DestroySurface(s);

    // ручные квады: глиф 'S' по UV из g_ch + угол атласа (0,0)-(0.05,0.05)
    {
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
        SDL_RenderClear(g_ren);
        SDL_FColor white{1, 1, 1, 1};
        auto quad = [&](float X, float Y, float W2, float H2, float u0, float v0, float u1,
                        float v1) {
            SDL_Vertex a[6] = {
                {{X, Y}, white, {u0, v0}},
                {{X + W2, Y}, white, {u1, v0}},
                {{X + W2, Y + H2}, white, {u1, v1}},
                {{X, Y}, white, {u0, v0}},
                {{X + W2, Y + H2}, white, {u1, v1}},
                {{X, Y + H2}, white, {u0, v1}},
            };
            if (!SDL_RenderGeometry(g_ren, g_fontTex, a, 6, nullptr, 0))
                std::fprintf(stderr, "geom: %s\n", SDL_GetError());
        };
        stbtt_bakedchar& cs = g_ch[int('S') - FIRST_CP];
        quad(200, 600, 60, 90, cs.x0 / float(ATLAS), cs.y0 / float(ATLAS), cs.x1 / float(ATLAS),
             cs.y1 / float(ATLAS));
        quad(320, 600, 60, 90, 0.f, 0.f, 0.05f, 0.05f); // угол: "!" и соседи
        SDL_Surface* m = SDL_RenderReadPixels(g_ren, nullptr);
        if (m) {
            SDL_SaveBMP(m, "manualquad.bmp");
            std::printf("ручные квады: manualquad.bmp\n");
            SDL_DestroySurface(m);
        }
    }

    // содержимое самой текстуры шрифта
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    if (SDL_RenderTexture(g_ren, g_fontTex, nullptr, nullptr) != 0)
        std::fprintf(stderr, "render texture: %s\n", SDL_GetError());
    SDL_Surface* t = SDL_RenderReadPixels(g_ren, nullptr);
    if (t) {
        if (SDL_SaveBMP(t, "fonttex.bmp") != 0) std::fprintf(stderr, "save tex: %s\n", SDL_GetError());
        std::printf("текстура шрифта: fonttex.bmp (%dx%d)\n", t->w, t->h);
        SDL_DestroySurface(t);
    }
    return 0;
}

void pumpEvents(bool* quit) {
    g_click = false;
    g_clickRaw = false;
    g_wheel = 0;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            *quit = true;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            g_mx = e.motion.x;
            g_my = e.motion.y;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (e.button.button == SDL_BUTTON_LEFT) {
                g_down = true;
                g_click = true;
                g_clickRaw = true;
                g_mx = e.button.x;
                g_my = e.button.y;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT) g_down = false;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            g_wheel = e.wheel.y;
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (g_focus == 1) g_cfg.gameDir += e.text.text;
            break;
        case SDL_EVENT_KEY_DOWN:
            if (e.key.key == SDLK_BACKSPACE) {
                if (g_focus == 1 && !g_cfg.gameDir.empty()) {
                    auto& s = g_cfg.gameDir;
                    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80)
                        s.pop_back();
                    if (!s.empty()) s.pop_back();
                }
            } else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_ESCAPE) {
                g_focus = 0;
            }
            break;
        default:
            break;
        }
    }
    // пока открыто combo-меню: клики не проходят в контент; клик мимо меню — закрывает его
    if (g_openCombo >= 0 && g_clickRaw) {
        bool inHeader = inside(g_ocHX, g_ocHY, g_ocHW, 30);
        bool inList = inside(g_ocX, g_ocY, g_ocW, 28.f * g_ocN + 4);
        if (!inHeader && !inList) g_openCombo = -1;
        g_click = false;
    }
}

} // namespace

int run() {
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    std::string title = std::string("ПОХМЕЛЬЕ v") + VERSION;
    g_win = SDL_CreateWindow(title.c_str(), W, H, 0);
    if (!g_win) {
        std::fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 2;
    }
    g_ren = SDL_CreateRenderer(g_win, nullptr);
    if (!g_ren) {
        std::fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 2;
    }
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    if (!initFont()) {
        // без шрифта работаем всё равно — но это почти наверняка ошибка дистрибутива
        logLine(LogLevel::Err, "UI работает без шрифта — текст не отобразится");
    }
    if (getenv("SG_FONT_PROBE") != nullptr) return fontProbe();

    g_cfg = cfgLoad();
    if (!g_cfg.extra.contains("settings")) {
        g_cfg.extra["settings"] = defaultSettings3050();
        logLine(LogLevel::Ok, "профиль RTX 3050 применён по умолчанию");
    }

    logLine(LogLevel::Ok, std::string("ПОХМЕЛЬЕ v") + VERSION + " · C++/SDL3 · ядро готово");
    logLine(LogLevel::Info, "данные: " + dataRoot());

    // авто-проверка обновлений на GitHub (как в VODKA — сама смотрит релизы)
    std::thread([] {
        std::string body, e;
        if (net::fetchText("https://api.github.com/repos/Dohwio/samogon-ot-bati/releases/latest",
                           &body, &e)) {
            auto p = body.find("\"tag_name\"");
            if (p == std::string::npos) return;
            auto c = body.find(':', p);
            auto q1 = body.find('"', c + 1);
            auto q2 = body.find('"', q1 + 1);
            if (q1 == std::string::npos || q2 == std::string::npos) return;
            std::string tag = body.substr(q1 + 1, q2 - q1 - 1);
            if (newerVer(VERSION, tag)) {
                std::lock_guard<std::mutex> lk(g_upMu);
                if (g_updateTo.empty()) {
                    g_updateTo = tag;
                    g_updateNew = true;
                }
            }
        }
    }).detach();

    const bool smoke = getenv("SG_SMOKE") != nullptr;
    int smokeFrames = 0;
    bool quit = false;
    while (!quit) {
        if (smoke && ++smokeFrames > 150) {
            if (getenv("SG_SHOT") != nullptr) {
                SDL_Surface* shot = SDL_RenderReadPixels(g_ren, nullptr);
                if (shot) {
                    SDL_SaveBMP(shot, "screen.bmp");
                    std::printf("скрин: screen.bmp\n");
                    SDL_DestroySurface(shot);
                }
            }
            quit = true;
        }
        pumpEvents(&quit);

        // тост «вышло обновление» — из главного потока (тосты не потокобезопасны)
        {
            std::lock_guard<std::mutex> lk(g_upMu);
            if (g_updateNew) {
                g_updateNew = false;
                toast("Вышло " + g_updateTo, "скачай свежий Setup с GitHub");
            }
        }

        // smoke: обходим все вкладки, скрин — главной (или SG_TAB=N — конкретная)
        if (smoke) {
            const char* sgt = getenv("SG_TAB");
            if (sgt) g_tab = std::atoi(sgt);
            else {
                if (smokeFrames < 150) g_tab = smokeFrames / 21;
                if (smokeFrames >= 138) g_tab = 0;
            }
        }

        // отложенный запуск: слой докачался — стартуем сразу (флоу не обрывается)
        if (g_pendingLaunch && !g_rtAll.load() && g_rtActive.load() < 0) {
            g_pendingLaunch = false;
            bool ok = rt::installed("runner", nullptr, nullptr);
            if (!ok)
                logLine(LogLevel::Warn, "слой не скачался — пробую фолбэки (пакет/напрямую)");
            std::string err;
            if (!game::launch(&err)) {
                g_launchErr = err;
                logLine(LogLevel::Err, "запуск: " + err);
                toast("Запуск прерван", err);
            } else {
                g_launchErr.clear();
                toast("Запуск", ok ? "слой готов — пошёл" : "пошёл — батя смотрит");
            }
        }

        // колесо над журналом
        if (g_tab == 6 && g_wheel != 0 && g_mx > SIDEBAR && g_openCombo < 0) {
            g_logScroll -= g_wheel * 40;
            if (g_logScroll < 0) g_logScroll = 0;
            if (g_logScroll > g_logScrollMax) g_logScroll = float(g_logScrollMax);
        }

        setColor(C_BG);
        SDL_RenderClear(g_ren);

        // сайдбар: бренд, навигация с иконками, футер
        fillRect(0, 0, SIDEBAR, H, C_SIDE);
        drawText(24, 26, "ПОХМЕЛЬЕ", C_GOLD, 1.5f);
        drawText(24, 56, "OT BATI · C++/SDL3", C_DIM, 0.9f);
        fillRect(24, 84, SIDEBAR - 48, 1, C_LINE);

        const char* tabs[] = {"ИГРА", "РАНТАЙМЫ", "СОХРАНЕНИЯ", "МОДЫ",
                              "ЖЕЛЕЗО", "НАСТРОЙКИ", "ЖУРНАЛ"};
        void (*icons[])(float, float, float, const SDL_FColor&) = {iconPlay, iconDown, iconSave,
                                                                   iconMods, iconChip, iconGear,
                                                                   iconLog};
        for (int i = 0; i < 7; i++) {
            float ty = 104 + i * 50;
            bool sel = g_tab == i;
            if (sel) fillRect(0, ty, 4, 46, C_GOLD);
            bool hov = inside(0, ty, SIDEBAR, 46);
            if (hov) fillRect(8, ty, SIDEBAR - 16, 46, sel ? C_ACC : C_PANEL);
            SDL_FColor ic = sel ? C_GOLD : (hov ? C_TEXT : C_DIM);
            icons[i](24, ty + 14, 18, ic);
            drawText(54, ty + 14, tabs[i], sel ? C_GOLD : (hov ? C_TEXT : C_DIM), 1.0f);
            if (hov && g_click) {
                g_tab = i;
                g_openCombo = -1;
            }
        }
        {
            std::string upd;
            {
                std::lock_guard<std::mutex> lk(g_upMu);
                upd = g_updateTo;
            }
            float fy = H - 92;
            fillRect(24, fy, SIDEBAR - 48, 1, C_LINE);
            if (!upd.empty()) {
                fillRect(24, fy + 14, 9, 9, C_GOLD);
                drawText(41, fy + 10, "вышло " + upd, C_GOLD, 0.95f);
                int st = g_dlState.load();
                std::string act;
                if (st == 0) act = "скачать обновление >>";
                else if (st == 1)
                    act = "скачивание " + std::to_string((long long)g_dlDone) + "%...";
                else if (st == 2) act = "УСТАНОВИТЬ (закроет лаунчер)";
                else {
                    std::lock_guard<std::mutex> lk(g_dlMu);
                    act = g_dlMsg.empty() ? "ошибка - повторить" : "ошибка: повторить";
                }
                bool hAct = inside(24, fy + 30, SIDEBAR - 48, 24);
                if (st == 1) {
                    // полоса прогресса
                    fillRect(24, fy + 34, SIDEBAR - 48, 6, C_SIDE);
                    fillRect(24, fy + 34, (SIDEBAR - 48) * float(g_dlDone) / 100.f, 6, C_GOLD);
                    drawText(24, fy + 46, act, C_TEXT, 0.85f);
                } else {
                    drawText(24, fy + 32, act, hAct ? C_TEXT : C_GOLD, 0.92f);
                    if (hAct && g_click) {
                        if (st == 0 || st == 3) startUpdateDownload();
                        else if (st == 2) updateInstallAndQuit();
                    }
                }
                drawText(24, fy + 66, "GPL-3.0 · фанат", C_DIM, 0.85f);
            } else {
                drawText(24, fy + 12, "v" + std::string(VERSION), C_TEXT, 0.95f);
                drawText(24, fy + 34, "GPL-3.0 · фанат", C_DIM, 0.9f);
            }
        }

        // контент
        switch (g_tab) {
        case 0: screenGame(); break;
        case 1: screenRuntimes(); break;
        case 2: screenSaves(); break;
        case 3: screenMods(); break;
        case 4: screenHardware(); break;
        case 5: screenSettings(); break;
        case 6: screenLog(); break;
        }
        // открытый dropdown — поверх всего (иначе следующие виджеты перекрывают)
        if (g_openCombo >= 0) drawComboOverlay();

        // автосохранение конфига (как в VODKA — настройки сохраняются сами)
        if (g_dirty) {
            static Uint64 lastAutoSave = 0;
            Uint64 nowTick = SDL_GetTicks();
            if (nowTick - lastAutoSave > 700) {
                lastAutoSave = nowTick;
                std::string asErr;
                if (cfgSave(g_cfg, &asErr)) g_dirty = false;
            }
        }

        drawToasts();
        SDL_RenderPresent(g_ren);
        SDL_Delay(8);
    }

    if (g_rtThread.joinable()) g_rtThread.detach();
    SDL_DestroyTexture(g_fontTex);
    if (g_fontTex2) SDL_DestroyTexture(g_fontTex2);
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    return 0;
}

} // namespace sg::ui
