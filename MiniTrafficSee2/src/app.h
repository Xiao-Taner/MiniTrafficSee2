#pragma once

#include <windows.h>
#include <shellapi.h>
#include <string>
#include "config.h"
#include "probe.h"
#include "x3ui_client.h"

class App {
public:
    App();
    ~App();

    int Run(HINSTANCE hInst);

private:
    bool Init(HINSTANCE hInst);
    void Cleanup();
    bool RegisterWindowClass(HINSTANCE hInst);
    bool CreateMainWindow(HINSTANCE hInst);
    void CreateTrayIcon();
    void RemoveTrayIcon();

    void ToggleClickThrough();
    void SetOpacity(int percent);
    void SaveConfig();

    void OnPaint();
    void ShowContextMenu(POINT pt);
    void OpenConfigInNotepad();
    void LogEvent(const std::wstring& msg);
    void ResizeToContent();
    void ApplyRoundRegion();
    void ToggleAutoStart();
    bool IsAutoStartEnabled() const;
    bool SetAutoStartEnabled(bool enabled);
    COLORREF ParseHexColor(const std::wstring& hex, COLORREF fallback) const;
    void ApplyRuntimeConfig();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    NOTIFYICONDATA nid_{};
    bool dragging_ = false;
    POINT drag_start_{};
    POINT win_start_{};

    AppConfig cfg_;
    ProbeManager probe_;
    X3uiClient x3ui_;
    std::wstring config_path_ = L"config.yaml";

    static constexpr UINT kMsgTray = WM_APP + 100;
    static constexpr UINT kTimerPaint = 1;
};
