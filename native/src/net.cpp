// САМОГОН ОТ БАТИ · сеть — реализация
#include "net.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "core.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp")
#endif

namespace sg::net {

#ifdef _WIN32

namespace {

struct WinHttpCtx {
    HINTERNET session = nullptr, conn = nullptr, req = nullptr;
    ~WinHttpCtx() {
        if (req) WinHttpCloseHandle(req);
        if (conn) WinHttpCloseHandle(conn);
        if (session) WinHttpCloseHandle(session);
    }
};

bool crack(const std::string& url, std::wstring& host, std::wstring& path, int& port,
           bool& secure, std::string* err) {
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256], pathBuf[2048];
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 2048;
    std::wstring wurl = wideFromUtf8(url);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) {
        if (err) *err = "не разобрал URL: " + url;
        return false;
    }
    host = hostBuf;
    path = uc.lpszUrlPath ? uc.lpszUrlPath : L"/";
    if (uc.lpszExtraInfo) path += uc.lpszExtraInfo;
    port = uc.nPort;
    secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    return true;
}

} // namespace

bool fetchText(const std::string& url, std::string* out, std::string* err, int timeoutSec) {
    std::wstring host, path;
    int port = 0;
    bool secure = false;
    if (!crack(url, host, path, port, secure, err)) return false;
    WinHttpCtx c;
    c.session = WinHttpOpen(L"SamogonOtBati/1.2", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!c.session) {
        if (err) *err = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(c.session, timeoutSec * 1000, timeoutSec * 1000, timeoutSec * 1000,
                       timeoutSec * 1000);
    c.conn = WinHttpConnect(c.session, host.c_str(),
                            INTERNET_PORT(port == 0 ? (secure ? 443 : 80) : port), 0);
    if (!c.conn) {
        if (err) *err = "WinHttpConnect failed: " + url;
        return false;
    }
    c.req = WinHttpOpenRequest(c.conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                               secure ? WINHTTP_FLAG_SECURE : 0);
    if (!c.req) {
        if (err) *err = "WinHttpOpenRequest failed: " + url;
        return false;
    }
    if (!WinHttpSendRequest(c.req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(c.req, nullptr)) {
        if (err) *err = "запрос не прошёл: " + url;
        return false;
    }
    DWORD status = 0, sz = sizeof(status);
    WinHttpQueryHeaders(c.req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        if (err) *err = "HTTP " + std::to_string(status) + ": " + url;
        return false;
    }
    out->clear();
    char buf[8192];
    DWORD got = 0;
    for (;;) {
        got = 0;
        if (!WinHttpReadData(c.req, buf, sizeof(buf), &got)) break;
        if (got == 0) break;
        out->append(buf, got);
    }
    return true;
}

bool download(const std::string& url, const std::string& dst, Progress* pb, std::string* err,
              int timeoutSec) {
    if (pb) (*pb)(1, "подключение");
    std::wstring host, path;
    int port = 0;
    bool secure = false;
    if (!crack(url, host, path, port, secure, err)) return false;
    WinHttpCtx c;
    c.session = WinHttpOpen(L"SamogonOtBati/1.2", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!c.session) {
        if (err) *err = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(c.session, timeoutSec * 1000, timeoutSec * 1000, timeoutSec * 1000,
                       timeoutSec * 1000);
    c.conn = WinHttpConnect(c.session, host.c_str(),
                            INTERNET_PORT(port == 0 ? (secure ? 443 : 80) : port), 0);
    if (!c.conn) {
        if (err) *err = "WinHttpConnect failed: " + url;
        return false;
    }
    c.req = WinHttpOpenRequest(c.conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                               secure ? WINHTTP_FLAG_SECURE : 0);
    if (!c.req) {
        if (err) *err = "WinHttpOpenRequest failed: " + url;
        return false;
    }
    if (!WinHttpSendRequest(c.req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(c.req, nullptr)) {
        if (err) *err = "запрос не прошёл: " + url;
        return false;
    }
    DWORD status = 0, sz = sizeof(status);
    WinHttpQueryHeaders(c.req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        if (err) *err = "HTTP " + std::to_string(status) + ": " + url;
        return false;
    }
    DWORD total = 0, tsz = sizeof(total);
    WinHttpQueryHeaders(c.req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &total, &tsz, WINHTTP_NO_HEADER_INDEX);
    FILE* f = nullptr;
#ifdef _WIN32
    _wfopen_s(&f, wideFromUtf8(dst).c_str(), L"wb");
#else
    f = fopen(dst.c_str(), "wb");
#endif
    if (!f) {
        if (err) *err = "не открылся файл: " + dst;
        return false;
    }
    char buf[1 << 16];
    DWORD got = 0;
    uint64_t done = 0;
    int lastPct = -1;
    for (;;) {
        got = 0;
        if (!WinHttpReadData(c.req, buf, sizeof(buf), &got)) break;
        if (got == 0) break;
        fwrite(buf, 1, got, f);
        done += got;
        if (pb && total > 0) {
            int pct = int(done * 100 / total);
            if (pct >= lastPct + 5 || pct >= 100) {
                lastPct = pct;
                (*pb)(pct > 100 ? 100 : pct, "загрузка");
            }
        }
    }
    fclose(f);
    if (pb) (*pb)(100, "загрузка завершена");
    return true;
}

#else // ---------------- Linux (curl) для тестов ----------------

namespace {
std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out += "'";
    return out;
}
} // namespace

bool fetchText(const std::string& url, std::string* out, std::string* err, int timeoutSec) {
    std::string cmd = "curl -sSL --fail --max-time " + std::to_string(timeoutSec) + " " +
                      shellQuote(url) + " 2>/dev/null";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) {
        if (err) *err = "curl не запустился";
        return false;
    }
    out->clear();
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), p)) > 0) out->append(buf, n);
    int rc = pclose(p);
    if (rc != 0) {
        if (err) *err = "скачивание не удалось: " + url;
        return false;
    }
    return true;
}

bool download(const std::string& url, const std::string& dst, Progress* pb, std::string* err,
              int timeoutSec) {
    if (pb) (*pb)(2, "подключение");
    mkDir(dst.substr(0, dst.find_last_of('/')));
    std::string cmd = "curl -sSL --fail --max-time " + std::to_string(timeoutSec) + " -o " +
                      shellQuote(dst) + " -w '%{http_code}' " + shellQuote(url) + " 2>/dev/null";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) {
        if (err) *err = "curl не запустился";
        return false;
    }
    char codeBuf[16] = {0};
    fread(codeBuf, 1, 15, p);
    int rc = pclose(p);
    std::string code = trim(codeBuf);
    if (rc != 0 || code != "200") {
        if (err) *err = "HTTP " + (code.empty() ? "?" : code) + ": " + url;
        return false;
    }
    if (pb) (*pb)(100, "загрузка завершена");
    return true;
}

#endif

} // namespace sg::net
