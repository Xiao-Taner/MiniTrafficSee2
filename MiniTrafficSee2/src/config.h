#pragma once

#include <string>
#include <vector>

struct ProbeTarget {
    std::wstring name;
    std::wstring host;
    std::wstring type;
    int port = 0;
    bool enabled = true;
    int interval_ms = 5000;
    int timeout_ms = 1200;
};

struct AppConfig {
    bool topmost = true;
    bool click_through = false;
    bool auto_start = false;
    int opacity = 80;
    int window_x = 120;
    int window_y = 120;
    int refresh_ms = 1000;
    int corner_radius = 10;
    int ui_row_height = 14;   // 表格行高（逻辑像素，会随 DPI 缩放）
    int ui_font_size = 11;    // 字体大小（逻辑像素）
    int ui_margin = 0;        // 表格上下左右边距
    int ui_name_width = 60;   // 第一列（名称）宽度
    int ui_rtt_width = 56;    // 第二列（RTT/用量）宽度
    int ui_loss_width = 40;   // 第三列（丢包/百分比）宽度
    int ui_cell_gap = 1;      // 列与列之间的间隙

    bool probe_enabled = true;
    int rtt_green_ms = 80;
    int rtt_yellow_ms = 180;
    int loss_green_pct = 0;
    int loss_yellow_pct = 5;
    int loss_window_samples = 20;
    std::wstring probe_proxy;  // 非空时 HTTPS/TCP 探测走此代理，如 "127.0.0.1:7890"，与浏览器代理一致
    std::vector<ProbeTarget> targets;

    std::wstring color_window_bg = L"#ECECE8";
    std::wstring color_name_bg = L"#D6D6D6";
    std::wstring color_text = L"#111111";
    std::wstring color_rtt_ok = L"#86D38C";
    std::wstring color_rtt_warn = L"#E4C96A";
    std::wstring color_rtt_bad = L"#D86767";
    std::wstring color_rtt_na = L"#BFBFBF";
    std::wstring color_loss_ok = L"#86D38C";
    std::wstring color_loss_warn = L"#E4C96A";
    std::wstring color_loss_bad = L"#D86767";
    std::wstring color_loss_na = L"#BFBFBF";

    bool x3ui_enabled = false;
    std::wstring base_url;
    std::wstring username;
    std::wstring password;
    std::wstring two_factor_code;
    std::wstring target_uuid;
    double traffic_total_gb = 0.0;
    std::wstring display_name = L"3x-ui";
    std::wstring cert_path;
    int pull_interval_sec = 300;
};

bool LoadConfigYaml(const std::wstring& path, AppConfig& cfg, std::wstring& err);
bool SaveConfigYaml(const std::wstring& path, const AppConfig& cfg, std::wstring& err);
