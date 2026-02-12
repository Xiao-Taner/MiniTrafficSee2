#include "probe.h"

#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <winhttp.h>
#include <algorithm>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "winhttp.lib")

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x800
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x2000
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY
#define WINHTTP_OPTION_REDIRECT_POLICY 77
#endif
#ifndef WINHTTP_REDIRECT_POLICY_ALWAYS
#define WINHTTP_REDIRECT_POLICY_ALWAYS 1
#endif

namespace {

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    return s;
}

// 解析 "host:port"，返回是否成功及 host/port 字符串（UTF-8）
bool ParseProxyHostPort(const std::wstring& proxy, std::string& out_host, std::string& out_port) {
    if (proxy.empty()) return false;
    auto colon = proxy.rfind(L':');
    if (colon == std::wstring::npos || colon + 1 >= proxy.size()) return false;
    std::wstring host_w = proxy.substr(0, colon);
    std::wstring port_w = proxy.substr(colon + 1);
    if (host_w.empty() || port_w.empty()) return false;
    for (wchar_t c : port_w) if (!iswdigit(c)) return false;
    out_host = WideToUtf8(host_w);
    out_port = WideToUtf8(port_w);
    return !out_host.empty() && !out_port.empty();
}

}  // namespace

ProbeManager::ProbeManager() = default;
ProbeManager::~ProbeManager() { Stop(); }

void ProbeManager::Start(const AppConfig& cfg) {
    Stop();
    {
        std::lock_guard<std::mutex> lk(mu_);
        proxy_ = cfg.probe_proxy;
        loss_window_samples_ = std::max(1, cfg.loss_window_samples);
        targets_ = cfg.targets;
        results_.assign(targets_.size(), ProbeResult{});
        samples_.assign(targets_.size(), std::deque<int>{});
        next_due_.assign(targets_.size(), std::chrono::steady_clock::now());
    }
    stop_ = false;
    thread_ = std::thread(&ProbeManager::ThreadMain, this);
}

void ProbeManager::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

std::vector<ProbeTarget> ProbeManager::GetTargets() const {
    std::lock_guard<std::mutex> lk(mu_);
    return targets_;
}

ProbeResult ProbeManager::GetResult(size_t i) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (i >= results_.size()) return ProbeResult{};
    return results_[i];
}

void ProbeManager::ThreadMain() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    while (!stop_) {
        auto now = std::chrono::steady_clock::now();
        std::vector<std::pair<size_t, ProbeTarget>> todo;

        {
            std::lock_guard<std::mutex> lk(mu_);
            for (size_t i = 0; i < targets_.size(); ++i) {
                if (!targets_[i].enabled) continue;
                if (now >= next_due_[i]) {
                    todo.push_back({i, targets_[i]});
                    next_due_[i] = now + std::chrono::milliseconds(std::max(500, targets_[i].interval_ms));
                }
            }
        }

        for (const auto& it : todo) {
            ProbeOne(it.first, it.second);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    WSACleanup();
}

void ProbeManager::ProbeOne(size_t i, const ProbeTarget& t) {
    int rtt = -1;
    std::wstring status = L"ok";

    std::wstring type = ToLower(t.type);
    if (type == L"icmp") rtt = ProbeIcmp(t);
    else if (type == L"tcp") rtt = ProbeTcp(t);
    else if (type == L"https") rtt = ProbeHttps(t);
    else status = L"bad_type";

    if (rtt < 0) status = L"timeout";

    std::lock_guard<std::mutex> lk(mu_);
    if (i < results_.size() && i < samples_.size()) {
        auto& hist = samples_[i];
        hist.push_back((rtt >= 0) ? 1 : 0);
        while (static_cast<int>(hist.size()) > loss_window_samples_) hist.pop_front();

        int ok_count = 0;
        for (int x : hist) ok_count += x;
        const int total = static_cast<int>(hist.size());
        const double loss = (total > 0) ? (100.0 * static_cast<double>(total - ok_count) / static_cast<double>(total)) : 0.0;

        results_[i].rtt_ms = rtt;
        results_[i].loss_percent = loss;
        results_[i].status = status;
    }
}

int ProbeManager::ProbeIcmp(const ProbeTarget& t) {
    HANDLE hIcmp = IcmpCreateFile();
    if (hIcmp == INVALID_HANDLE_VALUE) return -1;

    std::string host = WideToUtf8(t.host);
    IN_ADDR addr4{};
    if (InetPtonA(AF_INET, host.c_str(), &addr4) != 1) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* result = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || !result) {
            IcmpCloseHandle(hIcmp);
            return -1;
        }
        sockaddr_in* sa = reinterpret_cast<sockaddr_in*>(result->ai_addr);
        addr4 = sa->sin_addr;
        freeaddrinfo(result);
    }

    constexpr int kDataSize = 16;
    char sendData[kDataSize] = "MiniTrafficSee2";
    DWORD replySize = sizeof(ICMP_ECHO_REPLY) + kDataSize + 32;
    std::vector<char> reply(replySize);

    DWORD ret = IcmpSendEcho(hIcmp, addr4.S_un.S_addr, sendData, kDataSize, nullptr, reply.data(), replySize, std::max(200, t.timeout_ms));
    int out = -1;
    if (ret != 0) {
        auto* r = reinterpret_cast<ICMP_ECHO_REPLY*>(reply.data());
        out = static_cast<int>(r->RoundTripTime);
    }

    IcmpCloseHandle(hIcmp);
    return out;
}

int ProbeManager::ProbeTcp(const ProbeTarget& t) {
    std::string host = WideToUtf8(t.host);
    const int port_num = t.port > 0 ? t.port : 443;
    std::string port = std::to_string(port_num);
    if (host.empty()) return -1;

    std::wstring proxy_use = proxy_;
    const std::wstring pre1 = L"http://";
    const std::wstring pre2 = L"https://";
    if (proxy_use.size() >= pre1.size() && proxy_use.compare(0, pre1.size(), pre1) == 0)
        proxy_use = proxy_use.substr(pre1.size());
    else if (proxy_use.size() >= pre2.size() && proxy_use.compare(0, pre2.size(), pre2) == 0)
        proxy_use = proxy_use.substr(pre2.size());

    if (!proxy_use.empty()) {
        std::string proxy_host, proxy_port_str;
        if (!ParseProxyHostPort(proxy_use, proxy_host, proxy_port_str)) return -1;

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* result = nullptr;
        if (getaddrinfo(proxy_host.c_str(), proxy_port_str.c_str(), &hints, &result) != 0 || !result) return -1;

        int out = -1;
        for (addrinfo* p = result; p; p = p->ai_next) {
            SOCKET s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (s == INVALID_SOCKET) continue;

            u_long nb = 1;
            ioctlsocket(s, FIONBIO, &nb);

            auto t0 = std::chrono::steady_clock::now();
            int rc = connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen));
            if (rc == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set wfds;
                FD_ZERO(&wfds);
                FD_SET(s, &wfds);
                timeval tv{};
                tv.tv_sec = std::max(1, t.timeout_ms / 1000);
                tv.tv_usec = (t.timeout_ms % 1000) * 1000;
                rc = select(0, nullptr, &wfds, nullptr, &tv);
                if (rc > 0 && FD_ISSET(s, &wfds)) {
                    int soerr = 0;
                    int slen = sizeof(soerr);
                    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soerr), &slen);
                    rc = (soerr == 0) ? 0 : SOCKET_ERROR;
                } else rc = SOCKET_ERROR;
            }
            if (rc != 0) { closesocket(s); continue; }

            std::string connect_req = "CONNECT " + host + ":" + port + " HTTP/1.1\r\nHost: " + host + ":" + port + "\r\n\r\n";
            int sent = send(s, connect_req.data(), static_cast<int>(connect_req.size()), 0);
            if (sent <= 0 || sent != static_cast<int>(connect_req.size())) { closesocket(s); continue; }

            std::string resp;
            resp.reserve(2048);
            char buf[256];
            const int max_resp = 8192;
            while (resp.find("\r\n\r\n") == std::string::npos && resp.size() < static_cast<size_t>(max_resp)) {
                fd_set rfds;
                FD_ZERO(&rfds);
                FD_SET(s, &rfds);
                timeval tv{};
                tv.tv_sec = std::max(1, t.timeout_ms / 1000);
                tv.tv_usec = (t.timeout_ms % 1000) * 1000;
                if (select(0, &rfds, nullptr, nullptr, &tv) <= 0) break;
                int nr = recv(s, buf, sizeof(buf), 0);
                if (nr <= 0) break;
                resp.append(buf, buf + nr);
            }

            if (resp.find(" 200 ") != std::string::npos || resp.find(" 200\r\n") != std::string::npos) {
                out = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
            }
            closesocket(s);
            if (out >= 0) break;
        }
        freeaddrinfo(result);
        return out;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &result) != 0 || !result) return -1;

    int best = -1;
    for (addrinfo* p = result; p; p = p->ai_next) {
        SOCKET s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == INVALID_SOCKET) continue;

        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);

        auto t0 = std::chrono::steady_clock::now();
        int rc = connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen));
        if (rc == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{};
            tv.tv_sec = std::max(1, t.timeout_ms / 1000);
            tv.tv_usec = (t.timeout_ms % 1000) * 1000;
            rc = select(0, nullptr, &wfds, nullptr, &tv);
            if (rc > 0 && FD_ISSET(s, &wfds)) {
                int soerr = 0;
                int slen = sizeof(soerr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soerr), &slen);
                rc = (soerr == 0) ? 0 : SOCKET_ERROR;
            } else {
                rc = SOCKET_ERROR;
            }
        }

        if (rc == 0) {
            auto ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
            if (best < 0 || ms < best) best = ms;
        }

        closesocket(s);
    }

    freeaddrinfo(result);
    return best;
}

int ProbeManager::ProbeHttps(const ProbeTarget& t) {
    std::wstring proxy_use = proxy_;
    // 去掉代理字符串前的 http:// / https://，WinHTTP 需要 "host:port" 形式
    const std::wstring pre1 = L"http://";
    const std::wstring pre2 = L"https://";
    if (proxy_use.size() >= pre1.size() && proxy_use.compare(0, pre1.size(), pre1) == 0)
        proxy_use = proxy_use.substr(pre1.size());
    else if (proxy_use.size() >= pre2.size() && proxy_use.compare(0, pre2.size(), pre2) == 0)
        proxy_use = proxy_use.substr(pre2.size());

    DWORD access_type = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
    LPCWSTR proxy_name = WINHTTP_NO_PROXY_NAME;
    LPCWSTR proxy_bypass = WINHTTP_NO_PROXY_BYPASS;
    if (!proxy_use.empty()) {
        access_type = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        proxy_name = proxy_use.c_str();
        proxy_bypass = L"<local>";
    }

    HINTERNET hSession = WinHttpOpen(
        L"Mozilla/5.0 (compatible; MiniTrafficSee2/1.0)",
        access_type,
        proxy_name,
        proxy_bypass,
        0);
    if (!hSession) return -1;

    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

    INTERNET_PORT port = static_cast<INTERNET_PORT>((t.port > 0) ? t.port : 443);
    HINTERNET hConnect = WinHttpConnect(hSession, t.host.c_str(), port, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return -1;
    }

    DWORD timeout = std::max(1000, t.timeout_ms);
    WinHttpSetTimeouts(hSession, timeout, timeout, timeout, timeout);

    // 使用 GET 而非 HEAD：多数外网站点对 GET 支持更好，部分 CDN 对 HEAD 返回 405
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", L"/", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return -1;
    }

    DWORD redirect_policy = WINHTTP_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    auto t0 = std::chrono::steady_clock::now();
    BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(hRequest, nullptr);
    int out = -1;
    if (ok) {
        out = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return out;
}
