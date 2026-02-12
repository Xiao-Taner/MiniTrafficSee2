#include "config.h"

#include <windows.h>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cwctype>

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Trim(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && iswspace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

int Indent(const std::wstring& s) {
    int n = 0;
    while (n < static_cast<int>(s.size()) && s[n] == L' ') ++n;
    return n;
}

std::wstring StripQuotes(std::wstring s) {
    s = Trim(s);
    if (s.size() >= 2 && ((s.front() == L'"' && s.back() == L'"') || (s.front() == L'\'' && s.back() == L'\''))) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

bool ParseBool(const std::wstring& s, bool defv) {
    std::wstring v = Trim(s);
    std::transform(v.begin(), v.end(), v.begin(), towlower);
    if (v == L"true" || v == L"1" || v == L"yes" || v == L"on") return true;
    if (v == L"false" || v == L"0" || v == L"no" || v == L"off") return false;
    return defv;
}

int ParseInt(const std::wstring& s, int defv) {
    try { return std::stoi(Trim(s)); } catch (...) { return defv; }
}

double ParseDouble(const std::wstring& s, double defv) {
    try { return std::stod(Trim(s)); } catch (...) { return defv; }
}

bool SplitKV(const std::wstring& line, std::wstring& k, std::wstring& v) {
    const auto p = line.find(L':');
    if (p == std::wstring::npos) return false;
    k = Trim(line.substr(0, p));
    v = Trim(line.substr(p + 1));
    return !k.empty();
}

std::wstring Uncomment(const std::wstring& line) {
    bool in_single = false;
    bool in_double = false;
    for (size_t i = 0; i < line.size(); ++i) {
        wchar_t c = line[i];
        if (c == L'\'' && !in_double) in_single = !in_single;
        if (c == L'"' && !in_single) in_double = !in_double;
        if (c == L'#' && !in_single && !in_double) return line.substr(0, i);
    }
    return line;
}

void ParseTargetField(ProbeTarget& cur, const std::wstring& k, const std::wstring& v_raw) {
    std::wstring v = StripQuotes(v_raw);
    if (k == L"name") cur.name = v;
    else if (k == L"host") cur.host = v;
    else if (k == L"type") cur.type = v;
    else if (k == L"port") cur.port = ParseInt(v, cur.port);
    else if (k == L"enabled") cur.enabled = ParseBool(v, cur.enabled);
    else if (k == L"interval_ms") cur.interval_ms = ParseInt(v, cur.interval_ms);
    else if (k == L"timeout_ms") cur.timeout_ms = ParseInt(v, cur.timeout_ms);
}

}  // namespace

bool LoadConfigYaml(const std::wstring& path, AppConfig& cfg, std::wstring& err) {
    std::ifstream fin(path, std::ios::binary);
    if (!fin) {
        err = L"config.yaml not found";
        return false;
    }
    std::string bytes((std::istreambuf_iterator<char>(fin)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }

    cfg.targets.clear();

    std::wstringstream wss(Utf8ToWide(bytes));
    std::wstring line;
    std::wstring section;
    bool in_targets = false;
    ProbeTarget cur;
    bool has_cur = false;

    while (std::getline(wss, line)) {
        std::wstring no_comment = Uncomment(line);
        if (Trim(no_comment).empty()) continue;

        int ind = Indent(no_comment);
        std::wstring raw = Trim(no_comment);

        if (ind == 0 && raw.back() == L':') {
            if (in_targets && has_cur) {
                cfg.targets.push_back(cur);
                has_cur = false;
                cur = ProbeTarget{};
            }
            section = raw.substr(0, raw.size() - 1);
            in_targets = false;
            continue;
        }

        if (section == L"probe" && ind == 2 && raw == L"targets:") {
            in_targets = true;
            continue;
        }

        if (section == L"probe" && in_targets) {
            if (ind == 4 && raw.rfind(L"- ", 0) == 0) {
                if (has_cur) cfg.targets.push_back(cur);
                cur = ProbeTarget{};
                has_cur = true;

                std::wstring rest = Trim(raw.substr(2));
                if (!rest.empty()) {
                    std::wstring k, v;
                    if (SplitKV(rest, k, v)) ParseTargetField(cur, k, v);
                }
                continue;
            }
            if (has_cur && ind >= 6) {
                std::wstring k, v;
                if (SplitKV(raw, k, v)) ParseTargetField(cur, k, v);
                continue;
            }
        }

        std::wstring k, v;
        if (!SplitKV(raw, k, v)) continue;
        v = StripQuotes(v);

        if (section == L"app") {
            if (k == L"topmost") cfg.topmost = ParseBool(v, cfg.topmost);
            else if (k == L"click_through") cfg.click_through = ParseBool(v, cfg.click_through);
            else if (k == L"auto_start") cfg.auto_start = ParseBool(v, cfg.auto_start);
            else if (k == L"opacity") cfg.opacity = ParseInt(v, cfg.opacity);
            else if (k == L"window_x") cfg.window_x = ParseInt(v, cfg.window_x);
            else if (k == L"window_y") cfg.window_y = ParseInt(v, cfg.window_y);
            else if (k == L"refresh_ms") cfg.refresh_ms = ParseInt(v, cfg.refresh_ms);
            else if (k == L"corner_radius") cfg.corner_radius = ParseInt(v, cfg.corner_radius);
            else if (k == L"row_height") cfg.ui_row_height = ParseInt(v, cfg.ui_row_height);
            else if (k == L"font_size") cfg.ui_font_size = ParseInt(v, cfg.ui_font_size);
            else if (k == L"margin") cfg.ui_margin = ParseInt(v, cfg.ui_margin);
            else if (k == L"name_width") cfg.ui_name_width = ParseInt(v, cfg.ui_name_width);
            else if (k == L"rtt_width") cfg.ui_rtt_width = ParseInt(v, cfg.ui_rtt_width);
            else if (k == L"loss_width") cfg.ui_loss_width = ParseInt(v, cfg.ui_loss_width);
            else if (k == L"cell_gap") cfg.ui_cell_gap = ParseInt(v, cfg.ui_cell_gap);
        } else if (section == L"probe") {
            if (k == L"enabled") cfg.probe_enabled = ParseBool(v, cfg.probe_enabled);
            else if (k == L"loss_window_samples") cfg.loss_window_samples = ParseInt(v, cfg.loss_window_samples);
            else if (k == L"proxy") cfg.probe_proxy = v;
            else if (k == L"rtt_green_ms") cfg.rtt_green_ms = ParseInt(v, cfg.rtt_green_ms);
            else if (k == L"rtt_yellow_ms") cfg.rtt_yellow_ms = ParseInt(v, cfg.rtt_yellow_ms);
            else if (k == L"loss_green_pct") cfg.loss_green_pct = ParseInt(v, cfg.loss_green_pct);
            else if (k == L"loss_yellow_pct") cfg.loss_yellow_pct = ParseInt(v, cfg.loss_yellow_pct);
        } else if (section == L"thresholds") {
            if (k == L"rtt_green_max_ms") cfg.rtt_green_ms = ParseInt(v, cfg.rtt_green_ms);
            else if (k == L"rtt_yellow_max_ms") cfg.rtt_yellow_ms = ParseInt(v, cfg.rtt_yellow_ms);
            else if (k == L"loss_green_max_pct") cfg.loss_green_pct = ParseInt(v, cfg.loss_green_pct);
            else if (k == L"loss_yellow_max_pct") cfg.loss_yellow_pct = ParseInt(v, cfg.loss_yellow_pct);
            else if (k == L"loss_window_samples") cfg.loss_window_samples = ParseInt(v, cfg.loss_window_samples);
        } else if (section == L"colors") {
            if (k == L"window_bg") cfg.color_window_bg = v;
            else if (k == L"name_bg") cfg.color_name_bg = v;
            else if (k == L"text") cfg.color_text = v;
            else if (k == L"rtt_ok") cfg.color_rtt_ok = v;
            else if (k == L"rtt_warn") cfg.color_rtt_warn = v;
            else if (k == L"rtt_bad") cfg.color_rtt_bad = v;
            else if (k == L"rtt_na") cfg.color_rtt_na = v;
            else if (k == L"loss_ok") cfg.color_loss_ok = v;
            else if (k == L"loss_warn") cfg.color_loss_warn = v;
            else if (k == L"loss_bad") cfg.color_loss_bad = v;
            else if (k == L"loss_na") cfg.color_loss_na = v;
        } else if (section == L"x3ui") {
            if (k == L"enabled") cfg.x3ui_enabled = ParseBool(v, cfg.x3ui_enabled);
            else if (k == L"base_url") cfg.base_url = v;
            else if (k == L"username") cfg.username = v;
            else if (k == L"password") cfg.password = v;
            else if (k == L"two_factor_code") cfg.two_factor_code = v;
            else if (k == L"target_uuid") cfg.target_uuid = v;
            else if (k == L"traffic_total_gb") cfg.traffic_total_gb = ParseDouble(v, cfg.traffic_total_gb);
            else if (k == L"display_name") cfg.display_name = v;
            else if (k == L"cert_path") cfg.cert_path = v;
            else if (k == L"pull_interval_sec") cfg.pull_interval_sec = ParseInt(v, cfg.pull_interval_sec);
        }
    }

    if (in_targets && has_cur) cfg.targets.push_back(cur);
    if (cfg.opacity != 100 && cfg.opacity != 80 && cfg.opacity != 60 && cfg.opacity != 40) cfg.opacity = 80;
    if (cfg.refresh_ms < 100) cfg.refresh_ms = 1000;
    if (cfg.corner_radius < 0) cfg.corner_radius = 0;
    if (cfg.corner_radius > 30) cfg.corner_radius = 30;
    if (cfg.ui_row_height < 10) cfg.ui_row_height = 10;
    if (cfg.ui_row_height > 30) cfg.ui_row_height = 30;
    if (cfg.ui_font_size < 8) cfg.ui_font_size = 8;
    if (cfg.ui_font_size > 24) cfg.ui_font_size = 24;
    if (cfg.ui_margin < 0) cfg.ui_margin = 0;
    if (cfg.ui_margin > 10) cfg.ui_margin = 10;
    if (cfg.ui_name_width < 20) cfg.ui_name_width = 20;
    if (cfg.ui_name_width > 200) cfg.ui_name_width = 200;
    if (cfg.ui_rtt_width < 20) cfg.ui_rtt_width = 20;
    if (cfg.ui_rtt_width > 200) cfg.ui_rtt_width = 200;
    if (cfg.ui_loss_width < 20) cfg.ui_loss_width = 20;
    if (cfg.ui_loss_width > 200) cfg.ui_loss_width = 200;
    if (cfg.ui_cell_gap < 0) cfg.ui_cell_gap = 0;
    if (cfg.ui_cell_gap > 10) cfg.ui_cell_gap = 10;
    if (cfg.loss_window_samples < 1) cfg.loss_window_samples = 1;
    if (cfg.loss_window_samples > 200) cfg.loss_window_samples = 200;
    if (cfg.pull_interval_sec < 60) cfg.pull_interval_sec = 300;
    return true;
}

bool SaveConfigYaml(const std::wstring& path, const AppConfig& cfg, std::wstring& err) {
    std::ostringstream out;
    out << u8"# MiniTrafficSee2 统一配置文件（YAML）\n";
    out << u8"# 修改后需重启程序生效。\n\n";

    out << "app:\n";
    out << u8"  # 是否置顶显示\n";
    out << "  topmost: " << (cfg.topmost ? "true" : "false") << "\n";
    out << u8"  # 是否鼠标穿透（true 后无法直接拖动窗口）\n";
    out << "  click_through: " << (cfg.click_through ? "true" : "false") << "\n";
    out << u8"  # 开机自启：true/false\n";
    out << "  auto_start: " << (cfg.auto_start ? "true" : "false") << "\n";
    out << u8"  # 透明度：仅支持 100 / 80 / 60 / 40\n";
    out << "  opacity: " << cfg.opacity << "\n";
    out << u8"  # 窗口左上角坐标\n";
    out << "  window_x: " << cfg.window_x << "\n";
    out << "  window_y: " << cfg.window_y << "\n";
    out << u8"  # UI 刷新间隔（毫秒）\n";
    out << "  refresh_ms: " << cfg.refresh_ms << "\n";
    out << u8"  # 圆角半径（0-30）\n";
    out << "  corner_radius: " << cfg.corner_radius << "\n";
    out << u8"  # 表格行高（逻辑像素，建议 10-30）\n";
    out << "  row_height: " << cfg.ui_row_height << "\n";
    out << u8"  # 字体大小（逻辑像素，建议 8-24）\n";
    out << "  font_size: " << cfg.ui_font_size << "\n";
    out << u8"  # 表格边距（上下左右，0-10）\n";
    out << "  margin: " << cfg.ui_margin << "\n";
    out << u8"  # 三列宽度：名称 / RTT或用量 / 丢包或百分比（建议 20-200）\n";
    out << "  name_width: " << cfg.ui_name_width << "\n";
    out << "  rtt_width: " << cfg.ui_rtt_width << "\n";
    out << "  loss_width: " << cfg.ui_loss_width << "\n";
    out << u8"  # 列与列之间的间隙（0-10）\n";
    out << "  cell_gap: " << cfg.ui_cell_gap << "\n\n";

    out << "probe:\n";
    out << u8"  # 是否启用探测模块\n";
    out << "  enabled: " << (cfg.probe_enabled ? "true" : "false") << "\n";
    out << u8"  # 丢包率统计窗口（样本数，建议 10-50）\n";
    out << "  loss_window_samples: " << cfg.loss_window_samples << "\n";
    out << u8"  # 代理（与浏览器一致时填，如 127.0.0.1:7890；留空用系统代理）\n";
    out << "  proxy: \"" << WideToUtf8(cfg.probe_proxy) << "\"\n";
    out << "  targets:\n";
    out << u8"    # type 可选：ICMP / TCP / HTTPS\n";
    for (const auto& t : cfg.targets) {
        out << "    - name: \"" << WideToUtf8(t.name) << "\"\n";
        out << "      host: \"" << WideToUtf8(t.host) << "\"\n";
        out << "      type: \"" << WideToUtf8(t.type) << "\"\n";
        out << "      port: " << t.port << "\n";
        out << "      enabled: " << (t.enabled ? "true" : "false") << "\n";
        out << "      interval_ms: " << t.interval_ms << "\n";
        out << "      timeout_ms: " << t.timeout_ms << "\n";
    }
    out << "\n";

    out << u8"# 颜色阈值范围：\n";
    out << u8"# RTT <= rtt_green_max_ms 绿色\n";
    out << u8"# RTT <= rtt_yellow_max_ms 黄色\n";
    out << u8"# RTT >  rtt_yellow_max_ms 红色\n";
    out << u8"# Loss 同理\n";
    out << "thresholds:\n";
    out << "  rtt_green_max_ms: " << cfg.rtt_green_ms << "\n";
    out << "  rtt_yellow_max_ms: " << cfg.rtt_yellow_ms << "\n";
    out << "  loss_green_max_pct: " << cfg.loss_green_pct << "\n";
    out << "  loss_yellow_max_pct: " << cfg.loss_yellow_pct << "\n";
    out << "  loss_window_samples: " << cfg.loss_window_samples << "\n\n";

    out << "colors:\n";
    out << u8"  # 通用颜色（格式必须是 #RRGGBB）\n";
    out << "  window_bg: \"" << WideToUtf8(cfg.color_window_bg) << "\"\n";
    out << "  name_bg: \"" << WideToUtf8(cfg.color_name_bg) << "\"\n";
    out << "  text: \"" << WideToUtf8(cfg.color_text) << "\"\n";
    out << "\n";
    out << u8"  # RTT 列颜色\n";
    out << "  rtt_ok: \"" << WideToUtf8(cfg.color_rtt_ok) << "\"\n";
    out << "  rtt_warn: \"" << WideToUtf8(cfg.color_rtt_warn) << "\"\n";
    out << "  rtt_bad: \"" << WideToUtf8(cfg.color_rtt_bad) << "\"\n";
    out << "  rtt_na: \"" << WideToUtf8(cfg.color_rtt_na) << "\"\n";
    out << "\n";
    out << u8"  # Loss 列颜色\n";
    out << "  loss_ok: \"" << WideToUtf8(cfg.color_loss_ok) << "\"\n";
    out << "  loss_warn: \"" << WideToUtf8(cfg.color_loss_warn) << "\"\n";
    out << "  loss_bad: \"" << WideToUtf8(cfg.color_loss_bad) << "\"\n";
    out << "  loss_na: \"" << WideToUtf8(cfg.color_loss_na) << "\"\n\n";

    out << u8"# 以下 x3ui 段含敏感信息（账号、密码、URL 等），请勿提交到版本库或与他人共享\n";
    out << "x3ui:\n";
    out << u8"  # 是否启用 3x-ui 行显示\n";
    out << "  enabled: " << (cfg.x3ui_enabled ? "true" : "false") << "\n";
    out << u8"  # 例如：https://example.com/basepath\n";
    out << "  base_url: \"" << WideToUtf8(cfg.base_url) << "\"\n";
    out << "  username: \"" << WideToUtf8(cfg.username) << "\"\n";
    out << "  password: \"" << WideToUtf8(cfg.password) << "\"\n";
    out << "  two_factor_code: \"" << WideToUtf8(cfg.two_factor_code) << "\"\n";
    out << "  target_uuid: \"" << WideToUtf8(cfg.target_uuid) << "\"\n";
    out << u8"  # 总流量上限（GB）\n";
    out << "  traffic_total_gb: " << cfg.traffic_total_gb << "\n";
    out << u8"  # 浮窗最后一行第一列显示名\n";
    out << "  display_name: \"" << WideToUtf8(cfg.display_name) << "\"\n";
    out << u8"  # 证书路径（可空）\n";
    out << "  cert_path: \"" << WideToUtf8(cfg.cert_path) << "\"\n";
    out << u8"  # 拉取周期（秒，建议 >= 60）\n";
    out << "  pull_interval_sec: " << cfg.pull_interval_sec << "\n";

    std::ofstream fout(path, std::ios::binary);
    if (!fout) {
        err = L"failed to open config.yaml for write";
        return false;
    }
    const unsigned char bom[] = { 0xEF, 0xBB, 0xBF };
    fout.write(reinterpret_cast<const char*>(bom), sizeof(bom));
    std::string text = out.str();
    fout.write(text.data(), static_cast<std::streamsize>(text.size()));
    return true;
}
