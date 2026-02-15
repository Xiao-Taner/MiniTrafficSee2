#include "app.h"

#include <fstream>
#include <cstdint>
#include <windowsx.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>

namespace {

constexpr wchar_t kClassName[] = L"MiniTrafficSee2MainWnd";
constexpr UINT ID_MENU_PROBE_SETTINGS = 1001;
constexpr UINT ID_MENU_CLICK_THROUGH = 1003;
constexpr UINT ID_MENU_AUTO_START = 1004;
constexpr UINT ID_MENU_OPACITY_100 = 1100;
constexpr UINT ID_MENU_OPACITY_80 = 1101;
constexpr UINT ID_MENU_OPACITY_60 = 1102;
constexpr UINT ID_MENU_OPACITY_40 = 1103;
constexpr UINT ID_MENU_EXIT = 1999;

std::wstring FormatGb(unsigned long long bytes) {
    double gb = static_cast<double>(bytes) / 1024.0 / 1024.0 / 1024.0;
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.2f GB", gb);
    return buf;
}

}  // namespace

App::App() = default;
App::~App() { Cleanup(); }

int App::Run(HINSTANCE hInst) {
    // Keep text and geometry crisp on high-DPI displays.
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();
    }

    if (!Init(hInst)) {
        MessageBoxW(nullptr, L"MiniTrafficSee2 startup failed. Check MiniTrafficSee2.log in the exe folder.", L"MiniTrafficSee2", MB_OK | MB_ICONERROR);
        return 1;
    }

    MSG msg{};
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    Cleanup();
    return static_cast<int>(msg.wParam);
}

bool App::Init(HINSTANCE hInst) {
    hinst_ = hInst;
    LogEvent(L"Init start");

    // 获取程序所在目录，构建配置文件的完整路径
    wchar_t exe_path[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        std::wstring exe_dir = exe_path;
        size_t pos = exe_dir.rfind(L'\\');
        if (pos != std::wstring::npos) {
            exe_dir = exe_dir.substr(0, pos + 1);
            config_path_ = exe_dir + L"config.yaml";
        }
    }

    std::wstring err;
    if (!LoadConfigYaml(config_path_, cfg_, err)) {
        cfg_.targets = {
            ProbeTarget{L"日本VPS", L"1.1.1.1", L"ICMP", 0, true, 5000, 1200},
            ProbeTarget{L"ChatGPT", L"chatgpt.com", L"HTTPS", 443, true, 5000, 1500},
            ProbeTarget{L"Google", L"google.com", L"HTTPS", 443, true, 5000, 1500},
        };
        std::wstring save_err;
        SaveConfigYaml(config_path_, cfg_, save_err);
    }
    if (cfg_.auto_start != IsAutoStartEnabled()) {
        SetAutoStartEnabled(cfg_.auto_start);
    }
    cfg_.auto_start = IsAutoStartEnabled();

    if (!RegisterWindowClass(hInst)) {
        LogEvent(L"RegisterWindowClass failed: " + std::to_wstring(GetLastError()));
        return false;
    }
    LogEvent(L"RegisterWindowClass ok");
    if (!CreateMainWindow(hInst)) return false;

    CreateTrayIcon();
    SetTimer(hwnd_, kTimerPaint, std::max(200, cfg_.refresh_ms), nullptr);

    probe_.Start(cfg_);

    X3uiConfig xcfg;
    xcfg.enabled = cfg_.x3ui_enabled;
    xcfg.base_url = cfg_.base_url;
    xcfg.username = cfg_.username;
    xcfg.password = cfg_.password;
    xcfg.two_factor_code = cfg_.two_factor_code;
    xcfg.target_uuid = cfg_.target_uuid;
    xcfg.cert_path = cfg_.cert_path;
    xcfg.pull_interval_sec = cfg_.pull_interval_sec;
    x3ui_.Start(xcfg);

    ResizeToContent();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    return true;
}

void App::Cleanup() {
    probe_.Stop();
    x3ui_.Stop();
    RemoveTrayIcon();
}

bool App::RegisterWindowClass(HINSTANCE hInst) {
    WNDCLASSEX wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.lpszClassName = kClassName;
    wc.lpfnWndProc = App::WndProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = reinterpret_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    return RegisterClassExW(&wc) != 0;
}

bool App::CreateMainWindow(HINSTANCE hInst) {
    DWORD ex = WS_EX_LAYERED | WS_EX_TOOLWINDOW;
    if (cfg_.click_through) ex |= WS_EX_TRANSPARENT;

    LogEvent(L"CreateMainWindow x=" + std::to_wstring(cfg_.window_x) +
             L" y=" + std::to_wstring(cfg_.window_y) +
             L" opacity=" + std::to_wstring(cfg_.opacity));

    SetLastError(0);
    hwnd_ = CreateWindowExW(
        ex,
        kClassName,
        L"MiniTrafficSee2",
        WS_POPUP,
        cfg_.window_x,
        cfg_.window_y,
        274,
        180,
        nullptr,
        nullptr,
        hInst,
        this);

    if (!hwnd_) {
        const DWORD err1 = GetLastError();
        LogEvent(L"CreateWindowExW popup failed: " + std::to_wstring(err1));

        // Fallback is still borderless.
        SetLastError(0);
        hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            kClassName,
            L"MiniTrafficSee2",
            WS_POPUP,
            cfg_.window_x,
            cfg_.window_y,
            274,
            180,
            nullptr,
            nullptr,
            hInst,
            this);
        if (!hwnd_) {
            LogEvent(L"CreateWindowExW fallback failed: " + std::to_wstring(GetLastError()));
            return false;
        }
        LogEvent(L"CreateWindowExW fallback ok");
    }

    SetOpacity(cfg_.opacity);
    if (cfg_.topmost) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
    ApplyRoundRegion();
    return true;
}

void App::CreateTrayIcon() {
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid_.uCallbackMessage = kMsgTray;
    nid_.hIcon = reinterpret_cast<HICON>(LoadImageW(hinst_, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (!nid_.hIcon) nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid_.szTip, L"MiniTrafficSee2");
    Shell_NotifyIcon(NIM_ADD, &nid_);
}

void App::RemoveTrayIcon() {
    if (nid_.hWnd) Shell_NotifyIcon(NIM_DELETE, &nid_);
}

void App::ToggleClickThrough() {
    cfg_.click_through = !cfg_.click_through;
    LONG_PTR ex = GetWindowLongPtr(hwnd_, GWL_EXSTYLE);
    if (cfg_.click_through) ex |= WS_EX_TRANSPARENT;
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtr(hwnd_, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    SaveConfig();
}

void App::ToggleAutoStart() {
    const bool target = !cfg_.auto_start;
    if (SetAutoStartEnabled(target)) {
        cfg_.auto_start = target;
        SaveConfig();
    }
}

void App::SetOpacity(int percent) {
    if (percent != 100 && percent != 80 && percent != 60 && percent != 40) percent = 80;
    cfg_.opacity = percent;
    BYTE alpha = static_cast<BYTE>((255 * percent) / 100);
    SetLayeredWindowAttributes(hwnd_, 0, alpha, LWA_ALPHA);
}

void App::SaveConfig() {
    if (hwnd_) {
        RECT rc{};
        GetWindowRect(hwnd_, &rc);
        cfg_.window_x = rc.left;
        cfg_.window_y = rc.top;
    }

    std::wstring err;
    SaveConfigYaml(config_path_, cfg_, err);
}

void App::ApplyRuntimeConfig() {
    LONG_PTR ex = GetWindowLongPtr(hwnd_, GWL_EXSTYLE);
    if (cfg_.click_through) ex |= WS_EX_TRANSPARENT;
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtr(hwnd_, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd_, cfg_.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    SetOpacity(cfg_.opacity);
    ApplyRoundRegion();

    if (cfg_.auto_start != IsAutoStartEnabled()) {
        SetAutoStartEnabled(cfg_.auto_start);
    }
}

COLORREF App::ParseHexColor(const std::wstring& hex, COLORREF fallback) const {
    std::wstring s = hex;
    if (s.size() == 7 && s[0] == L'#') {
        const auto to_byte = [](wchar_t a, wchar_t b) -> int {
            auto cv = [](wchar_t c) -> int {
                if (c >= L'0' && c <= L'9') return c - L'0';
                if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
                if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
                return -1;
            };
            const int hi = cv(a);
            const int lo = cv(b);
            if (hi < 0 || lo < 0) return -1;
            return (hi << 4) | lo;
        };
        const int r = to_byte(s[1], s[2]);
        const int g = to_byte(s[3], s[4]);
        const int b = to_byte(s[5], s[6]);
        if (r >= 0 && g >= 0 && b >= 0) return RGB(r, g, b);
    }
    return fallback;
}

bool App::IsAutoStartEnabled() const {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t value[1024]{};
    DWORD type = REG_SZ;
    DWORD cb = sizeof(value);
    const LONG rc = RegQueryValueExW(key, L"MiniTrafficSee2", nullptr, &type, reinterpret_cast<LPBYTE>(value), &cb);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS && type == REG_SZ && value[0] != L'\0';
}

bool App::SetAutoStartEnabled(bool enabled) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }

    bool ok = false;
    if (enabled) {
        wchar_t exe_path[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::wstring cmd = L"\"";
            cmd += exe_path;
            cmd += L"\"";
            const DWORD cb = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
            ok = (RegSetValueExW(key, L"MiniTrafficSee2", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), cb) == ERROR_SUCCESS);
        }
    } else {
        const LONG rc = RegDeleteValueW(key, L"MiniTrafficSee2");
        ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(key);
    return ok;
}

void App::ResizeToContent() {
    if (!hwnd_) return;

    const UINT dpi = GetDpiForWindow(hwnd_);
    const auto scale = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };

    const int top = scale(cfg_.ui_margin);
    const int bottom = scale(cfg_.ui_margin);
    const int row_h = scale(cfg_.ui_row_height);
    const int gap = scale(cfg_.ui_cell_gap);
    const int name_w = scale(cfg_.ui_name_width);
    const int rtt_w = scale(cfg_.ui_rtt_width);
    const int loss_w = scale(cfg_.ui_loss_width);
    const int width = name_w + rtt_w + loss_w + (gap * 2);

    const int probe_rows = static_cast<int>(probe_.GetTargets().size());
    const int x3ui_rows = cfg_.x3ui_enabled ? 1 : 0;
    const int rows = std::max(1, probe_rows + x3ui_rows);
    const int height = top + (rows * row_h) + bottom;

    SetWindowPos(hwnd_, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ApplyRoundRegion();
}

void App::ApplyRoundRegion() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const int w = std::max(1, static_cast<int>(rc.right - rc.left));
    const int h = std::max(1, static_cast<int>(rc.bottom - rc.top));
    const int r = std::max(0, cfg_.corner_radius);
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r * 2, r * 2);
    SetWindowRgn(hwnd_, rgn, TRUE);
}

void App::OpenConfigInNotepad() {
    ShellExecute(hwnd_, L"open", L"notepad.exe", config_path_.c_str(), nullptr, SW_SHOWNORMAL);
}

void App::OnPaint() {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd_, &ps);

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const COLORREF window_bg = ParseHexColor(cfg_.color_window_bg, RGB(236, 236, 232));
    const COLORREF name_bg = ParseHexColor(cfg_.color_name_bg, RGB(214, 214, 214));
    const COLORREF text_color = ParseHexColor(cfg_.color_text, RGB(17, 17, 17));
    const COLORREF rtt_ok = ParseHexColor(cfg_.color_rtt_ok, RGB(134, 211, 140));
    const COLORREF rtt_warn = ParseHexColor(cfg_.color_rtt_warn, RGB(228, 201, 106));
    const COLORREF rtt_bad = ParseHexColor(cfg_.color_rtt_bad, RGB(216, 103, 103));
    const COLORREF rtt_na = ParseHexColor(cfg_.color_rtt_na, RGB(191, 191, 191));
    const COLORREF loss_ok = ParseHexColor(cfg_.color_loss_ok, RGB(134, 211, 140));
    const COLORREF loss_warn = ParseHexColor(cfg_.color_loss_warn, RGB(228, 201, 106));
    const COLORREF loss_bad = ParseHexColor(cfg_.color_loss_bad, RGB(216, 103, 103));
    const COLORREF loss_na = ParseHexColor(cfg_.color_loss_na, RGB(191, 191, 191));

    HBRUSH bg = CreateSolidBrush(window_bg);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, text_color);

    const UINT dpi = GetDpiForWindow(hwnd_);
    const auto scale = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };

    HFONT font = CreateFontW(
        -scale(cfg_.ui_font_size), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        FIXED_PITCH | FF_DONTCARE, L"Consolas");
    HGDIOBJ old_font = SelectObject(hdc, font);

    const int margin = scale(cfg_.ui_margin);
    const int row_h = scale(cfg_.ui_row_height);
    const int cell_gap = scale(cfg_.ui_cell_gap);
    const int name_w = scale(cfg_.ui_name_width);
    const int rtt_w = scale(cfg_.ui_rtt_width);
    const int loss_w = scale(cfg_.ui_loss_width);
    const int x_name = margin;
    const int x_rtt = x_name + name_w + cell_gap;
    const int x_loss = x_rtt + rtt_w + cell_gap;
    int y = margin;

    auto targets = probe_.GetTargets();
    for (size_t i = 0; i < targets.size(); ++i) {
        ProbeResult pr = probe_.GetResult(i);
        const std::wstring rtt_text = (pr.rtt_ms >= 0) ? (std::to_wstring(pr.rtt_ms) + L" ms") : L"--";
        wchar_t loss_text[32]{};
        swprintf_s(loss_text, L"%.0f%%", pr.loss_percent);

        COLORREF rtt_color = rtt_na;
        if (pr.rtt_ms >= 0) {
            if (pr.rtt_ms <= cfg_.rtt_green_ms) rtt_color = rtt_ok;
            else if (pr.rtt_ms <= cfg_.rtt_yellow_ms) rtt_color = rtt_warn;
            else rtt_color = rtt_bad;
        }

        COLORREF loss_color = loss_na;
        if (pr.rtt_ms >= 0) {
            if (pr.loss_percent <= cfg_.loss_green_pct) loss_color = loss_ok;
            else if (pr.loss_percent <= cfg_.loss_yellow_pct) loss_color = loss_warn;
            else loss_color = loss_bad;
        }

        RECT rc_name{ x_name, y, x_name + name_w, y + row_h };
        RECT rc_rtt{ x_rtt, y, x_rtt + rtt_w, y + row_h };
        RECT rc_loss{ x_loss, y, x_loss + loss_w, y + row_h };

        HBRUSH b_name = CreateSolidBrush(name_bg);
        HBRUSH b_rtt = CreateSolidBrush(rtt_color);
        HBRUSH b_loss = CreateSolidBrush(loss_color);
        FillRect(hdc, &rc_name, b_name);
        FillRect(hdc, &rc_rtt, b_rtt);
        FillRect(hdc, &rc_loss, b_loss);
        DeleteObject(b_name);
        DeleteObject(b_rtt);
        DeleteObject(b_loss);

        RECT tx_name = rc_name;
        RECT tx_rtt = rc_rtt;
        RECT tx_loss = rc_loss;
        tx_name.left += scale(4);
        tx_rtt.left += scale(4);
        tx_loss.left += scale(4);
        DrawTextW(hdc, targets[i].name.c_str(), -1, &tx_name, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        DrawTextW(hdc, rtt_text.c_str(), -1, &tx_rtt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        DrawTextW(hdc, loss_text, -1, &tx_loss, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        y += row_h;
    }

    X3uiState xs = x3ui_.GetState();
    if (cfg_.x3ui_enabled) {
        COLORREF c_rtt = rtt_na;
        COLORREF c_loss = loss_na;
        std::wstring used = L"--";
        std::wstring pct = L"--";
        if (xs.ok) {
            unsigned long long total = xs.up + xs.down;
            double used_gb = static_cast<double>(total) / 1024.0 / 1024.0 / 1024.0;
            if (cfg_.traffic_total_gb > 0.0) {
                wchar_t buf[64]{};
                if (used_gb < 10.0)
                    swprintf_s(buf, L"%.2f/%.0fG", used_gb, cfg_.traffic_total_gb);
                else if (used_gb < 100.0)
                    swprintf_s(buf, L"%.2f/%.0fG", used_gb, cfg_.traffic_total_gb);
                else
                    swprintf_s(buf, L"%.0f/%.0fG", used_gb, cfg_.traffic_total_gb);
                used = buf;
                double p = used_gb * 100.0 / cfg_.traffic_total_gb;
                swprintf_s(buf, L"%.0f%%", p);
                pct = buf;
                if (p < 70.0) {
                    c_rtt = rtt_ok;
                    c_loss = loss_ok;
                } else if (p < 90.0) {
                    c_rtt = rtt_warn;
                    c_loss = loss_warn;
                } else {
                    c_rtt = rtt_bad;
                    c_loss = loss_bad;
                }
            } else {
                used = FormatGb(total);
            }
        } else if (!xs.error.empty()) {
            used = xs.error.size() > 12 ? (xs.error.substr(0, 12) + L"..") : xs.error;
        }

        RECT rc_name{ x_name, y, x_name + name_w, y + row_h };
        RECT rc_rtt{ x_rtt, y, x_rtt + rtt_w, y + row_h };
        RECT rc_loss{ x_loss, y, x_loss + loss_w, y + row_h };
        HBRUSH b_name = CreateSolidBrush(name_bg);
        HBRUSH b_rtt = CreateSolidBrush(c_rtt);
        HBRUSH b_loss = CreateSolidBrush(c_loss);
        FillRect(hdc, &rc_name, b_name);
        FillRect(hdc, &rc_rtt, b_rtt);
        FillRect(hdc, &rc_loss, b_loss);
        DeleteObject(b_name);
        DeleteObject(b_rtt);
        DeleteObject(b_loss);

        RECT tx_name = rc_name;
        RECT tx_rtt = rc_rtt;
        RECT tx_loss = rc_loss;
        tx_name.left += scale(4);
        tx_rtt.left += scale(4);
        tx_loss.left += scale(4);
        std::wstring name = cfg_.display_name.empty() ? L"3x-ui" : cfg_.display_name;
        DrawTextW(hdc, name.c_str(), -1, &tx_name, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        DrawTextW(hdc, used.c_str(), -1, &tx_rtt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        DrawTextW(hdc, pct.c_str(), -1, &tx_loss, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    const int probe_rows = static_cast<int>(probe_.GetTargets().size());
    const int x3ui_rows = cfg_.x3ui_enabled ? 1 : 0;
    const int total_rows = std::max(1, probe_rows + x3ui_rows);
    const COLORREF border_gray = RGB(160, 160, 160);
    HPEN pen_border = CreatePen(PS_SOLID, 1, border_gray);
    HGDIOBJ old_pen = SelectObject(hdc, pen_border);
    const int table_right = x_loss + loss_w;
    const int table_bottom = margin + total_rows * row_h;
    for (int r = 1; r < total_rows; ++r) {
        int yy = margin + r * row_h;
        MoveToEx(hdc, x_name, yy, nullptr);
        LineTo(hdc, table_right, yy);
    }
    MoveToEx(hdc, x_name + name_w, margin, nullptr);
    LineTo(hdc, x_name + name_w, table_bottom);
    MoveToEx(hdc, x_rtt + rtt_w, margin, nullptr);
    LineTo(hdc, x_rtt + rtt_w, table_bottom);
    SelectObject(hdc, old_pen);
    DeleteObject(pen_border);

    SelectObject(hdc, old_font);
    DeleteObject(font);
    EndPaint(hwnd_, &ps);
}

void App::ShowContextMenu(POINT pt) {
    HMENU menu = CreatePopupMenu();
    HMENU sub = CreatePopupMenu();

    AppendMenu(menu, MF_STRING, ID_MENU_PROBE_SETTINGS, L"探测设置");
    AppendMenu(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenu(menu, MF_STRING | (cfg_.click_through ? MF_CHECKED : 0), ID_MENU_CLICK_THROUGH, L"鼠标穿透");
    AppendMenu(menu, MF_STRING | (cfg_.auto_start ? MF_CHECKED : 0), ID_MENU_AUTO_START, L"开机自启");

    AppendMenu(sub, MF_STRING | ((cfg_.opacity == 100) ? MF_CHECKED : 0), ID_MENU_OPACITY_100, L"100%");
    AppendMenu(sub, MF_STRING | ((cfg_.opacity == 80) ? MF_CHECKED : 0), ID_MENU_OPACITY_80, L"80%");
    AppendMenu(sub, MF_STRING | ((cfg_.opacity == 60) ? MF_CHECKED : 0), ID_MENU_OPACITY_60, L"60%");
    AppendMenu(sub, MF_STRING | ((cfg_.opacity == 40) ? MF_CHECKED : 0), ID_MENU_OPACITY_40, L"40%");
    AppendMenu(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"透明度");

    AppendMenu(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenu(menu, MF_STRING, ID_MENU_EXIT, L"退出");

    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(sub);
    DestroyMenu(menu);
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCT*>(lp);
        auto* self_from_create = reinterpret_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self_from_create));
        return TRUE;
    }

    App* self = reinterpret_cast<App*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_NCDESTROY) {
        SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
    }
    return self->HandleMessage(msg, wp, lp);
}

LRESULT App::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        OnPaint();
        return 0;
    case WM_TIMER:
        if (wp == kTimerPaint) {
            ResizeToContent();
            InvalidateRect(hwnd_, nullptr, TRUE);
        }
        return 0;
    case WM_RBUTTONUP: {
        POINT pt;
        GetCursorPos(&pt);
        ShowContextMenu(pt);
        return 0;
    }
    case WM_LBUTTONDOWN:
        dragging_ = true;
        drag_start_.x = GET_X_LPARAM(lp);
        drag_start_.y = GET_Y_LPARAM(lp);
        {
            RECT rc{};
            GetWindowRect(hwnd_, &rc);
            win_start_.x = rc.left;
            win_start_.y = rc.top;
        }
        SetCapture(hwnd_);
        return 0;
    case WM_MOUSEMOVE:
        if (dragging_) {
            POINT cur;
            GetCursorPos(&cur);
            int nx = cur.x - drag_start_.x;
            int ny = cur.y - drag_start_.y;
            SetWindowPos(hwnd_, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging_) {
            dragging_ = false;
            ReleaseCapture();
            SaveConfig();
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_MENU_PROBE_SETTINGS:
            OpenConfigInNotepad();
            return 0;
        case ID_MENU_CLICK_THROUGH:
            ToggleClickThrough();
            return 0;
        case ID_MENU_AUTO_START:
            ToggleAutoStart();
            return 0;
        case ID_MENU_OPACITY_100:
            SetOpacity(100); SaveConfig(); return 0;
        case ID_MENU_OPACITY_80:
            SetOpacity(80); SaveConfig(); return 0;
        case ID_MENU_OPACITY_60:
            SetOpacity(60); SaveConfig(); return 0;
        case ID_MENU_OPACITY_40:
            SetOpacity(40); SaveConfig(); return 0;
        case ID_MENU_EXIT:
            DestroyWindow(hwnd_);
            return 0;
        default:
            break;
        }
        break;
    case kMsgTray:
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
            POINT pt;
            GetCursorPos(&pt);
            ShowContextMenu(pt);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd_, kTimerPaint);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void App::LogEvent(const std::wstring& msg) {
    std::wofstream out(L"MiniTrafficSee2.log", std::ios::app);
    if (!out) return;
    out << L"[" << GetTickCount64() << L"] " << msg << L"\r\n";
}
