#include "x3ui_client.h"

#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <regex>
#include <chrono>
#include <vector>

#pragma comment(lib, "winhttp.lib")

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x800
#endif
#ifndef SECURITY_FLAG_IGNORE_UNKNOWN_CA
#define SECURITY_FLAG_IGNORE_UNKNOWN_CA 0x00000100
#endif
#ifndef SECURITY_FLAG_IGNORE_CERT_CN_INVALID
#define SECURITY_FLAG_IGNORE_CERT_CN_INVALID 0x00001000
#endif
#ifndef SECURITY_FLAG_IGNORE_CERT_DATE_INVALID
#define SECURITY_FLAG_IGNORE_CERT_DATE_INVALID 0x00002000
#endif
#ifndef WINHTTP_CALLBACK_STATUS_SECURE_FAILURE
#define WINHTTP_CALLBACK_STATUS_SECURE_FAILURE 0x1000
#endif
#ifndef WINHTTP_CALLBACK_FLAG_SECURE_FAILURE
#define WINHTTP_CALLBACK_FLAG_SECURE_FAILURE 0x1000
#endif

namespace {

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    return s;
}

bool ParseUrl(const std::wstring& url, bool& secure, std::wstring& host, INTERNET_PORT& port, std::wstring& path) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[1024]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));

    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    port = uc.nPort;
    host.assign(uc.lpszHostName, uc.dwHostNameLength);
    path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (path.empty()) path = L"/";
    return true;
}

std::wstring JsonEscape(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'\\') out += L"\\\\";
        else if (c == L'\"') out += L"\\\"";
        else out += c;
    }
    return out;
}

bool JsonSuccess(const std::wstring& s) {
    static const std::wregex re(L"\"success\"\\s*:\\s*true", std::regex::icase);
    return std::regex_search(s, re);
}

// 从 obj 首元素取 up/down，与 3x-ui 接口 getClientTrafficsById 返回格式一致
bool ExtractUpDown(const std::wstring& s, unsigned long long& up, unsigned long long& down) {
    size_t start = 0;
    auto pos_obj = s.find(L"\"obj\"");
    if (pos_obj != std::wstring::npos) start = pos_obj;
    std::wstring sub = s.substr(start);
    std::wregex re_up(L"\"up\"\\s*:\\s*(\\d+)", std::regex::icase);
    std::wregex re_down(L"\"down\"\\s*:\\s*(\\d+)", std::regex::icase);
    std::wsmatch m1, m2;
    if (!std::regex_search(sub, m1, re_up)) return false;
    if (!std::regex_search(sub, m2, re_down)) return false;
    try {
        up = std::stoull(m1[1].str());
        down = std::stoull(m2[1].str());
        return true;
    } catch (...) {
        return false;
    }
}

std::wstring FindMsg(const std::wstring& s) {
    std::wregex re(L"\"msg\"\\s*:\\s*\"([^\"]*)\"", std::regex::icase);
    std::wsmatch m;
    if (std::regex_search(s, m, re)) return m[1].str();
    return L"";
}

bool ReadAllResponse(HINTERNET req, std::wstring& text) {
    std::string bytes;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) return false;
        if (avail == 0) break;
        std::vector<char> buf(avail);
        DWORD read = 0;
        if (!WinHttpReadData(req, buf.data(), avail, &read)) return false;
        bytes.append(buf.data(), buf.data() + read);
    }
    text = Utf8ToWide(bytes);
    return true;
}

void CALLBACK WinHttpStatusCallback(HINTERNET hInternet, DWORD_PTR dwContext, DWORD dwInternetStatus,
    LPVOID lpvStatusInformation, DWORD dwStatusInformationLength) {
    (void)lpvStatusInformation;
    (void)dwStatusInformationLength;
    if (dwInternetStatus == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE && dwContext == 1) {
        DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
        WinHttpSetOption(hInternet, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    }
}

void SetupSessionOptions(HINTERNET s, int timeout_ms, bool use_tls12, bool set_cert_callback) {
    if (timeout_ms > 0)
        WinHttpSetTimeouts(s, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    if (use_tls12) {
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    if (set_cert_callback)
        WinHttpSetStatusCallback(s, WinHttpStatusCallback, WINHTTP_CALLBACK_FLAG_SECURE_FAILURE, 0);
}

void SetRequestContextIgnoreCert(HINTERNET req) {
    DWORD_PTR ctx = 1;
    WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof(ctx));
}

}  // namespace

X3uiClient::X3uiClient() = default;
X3uiClient::~X3uiClient() { Stop(); }

void X3uiClient::Start(const X3uiConfig& cfg) {
    Stop();
    cfg_ = cfg;
    stop_ = false;
    thread_ = std::thread(&X3uiClient::ThreadMain, this);
}

void X3uiClient::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    cookie_.clear();
}

X3uiState X3uiClient::GetState() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_;
}

bool X3uiClient::IsSafeUuid(const std::wstring& s) const {
    if (s.size() != 36) return false;
    int hy = 0;
    for (wchar_t c : s) {
        if (c == L'-') {
            ++hy;
            continue;
        }
        if (!iswxdigit(c)) return false;
    }
    return hy == 4;
}

bool X3uiClient::Validate(std::wstring& err) const {
    std::wstring base = ToLower(cfg_.base_url);
    if (base.rfind(L"https://", 0) != 0) {
        err = L"x3ui.base_url must start with https://";
        return false;
    }
    if (cfg_.username.empty() || cfg_.password.empty()) {
        err = L"x3ui username/password required";
        return false;
    }
    if (!IsSafeUuid(cfg_.target_uuid)) {
        err = L"x3ui.target_uuid format invalid";
        return false;
    }
    return true;
}

bool X3uiClient::Login(std::wstring& err) {
    int status = 0;
    std::wstring text;
    std::wstring set_cookie;

    std::wstring url = cfg_.base_url;
    if (!url.empty() && url.back() == L'/') url.pop_back();
    url += L"/login";

    std::wstring body = L"{";
    body += L"\"username\":\"" + JsonEscape(cfg_.username) + L"\",";
    body += L"\"password\":\"" + JsonEscape(cfg_.password) + L"\",";
    body += L"\"twoFactorCode\":\"" + JsonEscape(cfg_.two_factor_code) + L"\"";
    body += L"}";

    if (!HttpPostJson(url, body, status, text, set_cookie, err)) return false;
    if (status != 200) {
        err = L"login http status " + std::to_wstring(status);
        return false;
    }
    if (!JsonSuccess(text)) {
        err = L"login rejected";
        return false;
    }

    cookie_ = set_cookie;
    logged_in_ = true;
    return true;
}

bool X3uiClient::FetchTrafficOnce(unsigned long long& up, unsigned long long& down, int& status, std::wstring& err) {
    std::wstring url = cfg_.base_url;
    if (!url.empty() && url.back() == L'/') url.pop_back();
    url += L"/panel/api/inbounds/getClientTrafficsById/" + cfg_.target_uuid;

    std::wstring text;
    if (!HttpGet(url, cookie_, status, text, err)) return false;

    if (status != 200) {
        err = L"traffic api http status " + std::to_wstring(status);
        return false;
    }

    if (!JsonSuccess(text)) {
        std::wstring msg = ToLower(FindMsg(text));
        if (msg.find(L"login") != std::wstring::npos || msg.find(L"auth") != std::wstring::npos ||
            msg.find(L"session") != std::wstring::npos || msg.find(L"cookie") != std::wstring::npos) {
            err = L"need relogin";
        } else {
            err = L"traffic api rejected";
        }
        return false;
    }

    if (!ExtractUpDown(text, up, down)) {
        err = L"traffic api parse error";
        return false;
    }
    return true;
}

bool X3uiClient::GetClientTraffic(unsigned long long& up, unsigned long long& down, std::wstring& err) {
    if (!logged_in_) {
        if (!Login(err)) return false;
    }

    int status = 0;
    if (FetchTrafficOnce(up, down, status, err)) return true;

    if (status == 401 || status == 403 || status == 404 || err == L"need relogin") {
        logged_in_ = false;
        if (!Login(err)) return false;
        int status2 = 0;
        return FetchTrafficOnce(up, down, status2, err);
    }
    return false;
}

bool X3uiClient::HttpPostJson(const std::wstring& url, const std::wstring& body, int& status, std::wstring& text, std::wstring& set_cookie, std::wstring& err) {
    bool secure = false;
    std::wstring host;
    INTERNET_PORT port = 0;
    std::wstring path;
    if (!ParseUrl(url, secure, host, port, path)) {
        err = L"invalid url";
        return false;
    }

    HINTERNET s = WinHttpOpen(L"MiniTrafficSee2/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) {
        err = L"WinHttpOpen failed";
        return false;
    }
    int timeout_ms = std::max(3, cfg_.timeout_sec) * 1000;
    SetupSessionOptions(s, timeout_ms, true, !cfg_.cert_path.empty());

    HINTERNET c = WinHttpConnect(s, host.c_str(), port, 0);
    if (!c) {
        WinHttpCloseHandle(s);
        err = L"WinHttpConnect failed";
        return false;
    }

    DWORD flags = secure ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET r = WinHttpOpenRequest(c, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!r) {
        WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        err = L"WinHttpOpenRequest failed";
        return false;
    }
    if (secure && !cfg_.cert_path.empty())
        SetRequestContextIgnoreCert(r);

    std::string body8 = WideToUtf8(body);
    const wchar_t* hdr = L"Content-Type: application/json\r\nAccept: application/json\r\n";
    BOOL ok = WinHttpSendRequest(r, hdr, static_cast<DWORD>(wcslen(hdr)), (LPVOID)body8.data(), static_cast<DWORD>(body8.size()), static_cast<DWORD>(body8.size()), 0);
    if (ok) ok = WinHttpReceiveResponse(r, nullptr);
    if (!ok) {
        err = L"post request failed";
        WinHttpCloseHandle(r);
        WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return false;
    }

    DWORD sc = 0;
    DWORD sz = sizeof(sc);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &sc, &sz, WINHTTP_NO_HEADER_INDEX);
    status = static_cast<int>(sc);

    DWORD idx = 0;
    wchar_t ck[2048]{};
    DWORD ck_sz = sizeof(ck);
    if (WinHttpQueryHeaders(r, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, ck, &ck_sz, &idx)) {
        std::wstring one(ck);
        auto p = one.find(L';');
        set_cookie = (p == std::wstring::npos) ? one : one.substr(0, p);
    }

    if (!ReadAllResponse(r, text)) {
        err = L"read response failed";
        WinHttpCloseHandle(r);
        WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return false;
    }

    WinHttpCloseHandle(r);
    WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return true;
}

bool X3uiClient::HttpGet(const std::wstring& url, const std::wstring& cookie, int& status, std::wstring& text, std::wstring& err) {
    bool secure = false;
    std::wstring host;
    INTERNET_PORT port = 0;
    std::wstring path;
    if (!ParseUrl(url, secure, host, port, path)) {
        err = L"invalid url";
        return false;
    }

    HINTERNET s = WinHttpOpen(L"MiniTrafficSee2/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) {
        err = L"WinHttpOpen failed";
        return false;
    }
    int timeout_ms = std::max(3, cfg_.timeout_sec) * 1000;
    SetupSessionOptions(s, timeout_ms, true, !cfg_.cert_path.empty());

    HINTERNET c = WinHttpConnect(s, host.c_str(), port, 0);
    if (!c) {
        WinHttpCloseHandle(s);
        err = L"WinHttpConnect failed";
        return false;
    }

    DWORD flags = secure ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET r = WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!r) {
        WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        err = L"WinHttpOpenRequest failed";
        return false;
    }
    if (secure && !cfg_.cert_path.empty())
        SetRequestContextIgnoreCert(r);

    std::wstring hdr = L"Accept: application/json\r\n";
    if (!cookie.empty()) hdr += L"Cookie: " + cookie + L"\r\n";

    BOOL ok = WinHttpSendRequest(r, hdr.c_str(), static_cast<DWORD>(hdr.size()), WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(r, nullptr);
    if (!ok) {
        err = L"get request failed";
        WinHttpCloseHandle(r);
        WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return false;
    }

    DWORD sc = 0;
    DWORD sz = sizeof(sc);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &sc, &sz, WINHTTP_NO_HEADER_INDEX);
    status = static_cast<int>(sc);

    if (!ReadAllResponse(r, text)) {
        err = L"read response failed";
        WinHttpCloseHandle(r);
        WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return false;
    }

    WinHttpCloseHandle(r);
    WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return true;
}

void X3uiClient::ThreadMain() {
    std::wstring err;
    if (!cfg_.enabled) {
        std::lock_guard<std::mutex> lk(mu_);
        state_.ok = false;
        state_.error = L"x3ui disabled";
        return;
    }
    if (!Validate(err)) {
        std::lock_guard<std::mutex> lk(mu_);
        state_.ok = false;
        state_.error = err;
        return;
    }

    while (!stop_) {
        unsigned long long up = 0;
        unsigned long long down = 0;
        std::wstring e;

        bool ok = GetClientTraffic(up, down, e);
        {
            std::lock_guard<std::mutex> lk(mu_);
            state_.ok = ok;
            if (ok) {
                state_.up = up;
                state_.down = down;
                state_.error.clear();
            } else {
                state_.error = e;
            }
        }

        int s = std::max(60, cfg_.pull_interval_sec);
        for (int i = 0; i < s && !stop_; ++i) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
}
