#pragma once

#include <string>
#include <mutex>
#include <atomic>
#include <thread>

struct X3uiState {
    bool ok = false;
    unsigned long long up = 0;
    unsigned long long down = 0;
    std::wstring error;
};

struct X3uiConfig {
    bool enabled = false;
    std::wstring base_url;
    std::wstring username;
    std::wstring password;
    std::wstring two_factor_code;
    std::wstring target_uuid;
    std::wstring cert_path;   // 可选，非空时用于自签名/自定义 CA（当前实现为忽略服务器证书校验）
    int timeout_sec = 15;
    int pull_interval_sec = 300;
};

class X3uiClient {
public:
    X3uiClient();
    ~X3uiClient();

    void Start(const X3uiConfig& cfg);
    void Stop();

    X3uiState GetState() const;

private:
    void ThreadMain();
    bool IsSafeUuid(const std::wstring& s) const;
    bool Validate(std::wstring& err) const;
    bool Login(std::wstring& err);
    bool FetchTrafficOnce(unsigned long long& up, unsigned long long& down, int& status, std::wstring& err);
    bool GetClientTraffic(unsigned long long& up, unsigned long long& down, std::wstring& err);

    bool HttpPostJson(const std::wstring& url, const std::wstring& body, int& status, std::wstring& text, std::wstring& set_cookie, std::wstring& err);
    bool HttpGet(const std::wstring& url, const std::wstring& cookie, int& status, std::wstring& text, std::wstring& err);

    X3uiConfig cfg_;
    mutable std::mutex mu_;
    X3uiState state_;
    std::wstring cookie_;
    bool logged_in_ = false;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};
