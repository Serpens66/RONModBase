#pragma once
#include "core/api.hpp"
#include "core/launcher_language.hpp"
#include "core/activation.hpp"
#include "core/platform.hpp"
#include "manager_ui.hpp"
#include "lobby_panel.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "outcome_launcher.hpp"
#endif

#include <format>
#include <fstream>
#include <memory>

namespace rf::launcher {

class SessionStatus {
    LobbyPanel lobby_;
    Handle mapping_;
    std::unique_ptr<const activation::Channel, decltype(&UnmapViewOfFile)> channel_{nullptr, &UnmapViewOfFile};
    std::filesystem::path destination_;
    Log& log_;
    const std::string engine_;
    DWORD pid_{};
    LONG sequence_{};
    activation::Report report_;
    bool stale_{};
    HWND window_{}, contents_{};
    const bool german_ = rf::launcher_german();
    static constexpr wchar_t class_name[] = L"RONModBase.SessionStatus.1";

    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM w, LPARAM l) {
        switch (message) {
        case WM_COMMAND:
            if (LOWORD(w)==2 && HIWORD(w)==BN_CLICKED) {
                if (auto* panel=reinterpret_cast<LobbyPanel*>(GetWindowLongPtrW(window,GWLP_USERDATA))) panel->refresh(true);
            }
            return 0;
        case WM_SIZE:
            if (const auto text = GetDlgItem(window, 1))
                MoveWindow(text, 0, 36, LOWORD(l), std::max(0, HIWORD(l)-36), TRUE);
            return 0;
        case WM_SETFOCUS:
            if (const auto text = GetDlgItem(window, 1)) SetFocus(text);
            return 0;
        case WM_CLOSE:
            // Keep the live view reachable from the taskbar without affecting the game.
            ShowWindow(window, SW_MINIMIZE);
            return 0;
        default: return DefWindowProcW(window, message, w, l);
        }
    }

    void open() {
        WNDCLASSW cls{};
        cls.lpfnWndProc = dispatch;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = class_name;
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        RECT work{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return;
        window_ = CreateWindowExW(0, class_name, L"RONModBase", WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, std::min<LONG>(960, work.right - work.left),
            std::min<LONG>(680, work.bottom - work.top), nullptr, nullptr, cls.hInstance, nullptr);
        if (!window_) return;
        contents_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            0, 0, 0, 0, window_, reinterpret_cast<HMENU>(1), cls.hInstance, nullptr);
        if (!contents_) return;
        SendMessageW(contents_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SendMessageW(contents_, EM_SETLIMITTEXT, sizeof(channel_->text), 0);
        RECT client{};
        GetClientRect(window_, &client);
        SetWindowLongPtrW(window_,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(&lobby_));
        auto button=CreateWindowExW(0,L"BUTTON",german_?L"Lobby-Einstellungen…":L"Lobby settings…",
            WS_CHILD|WS_VISIBLE|WS_TABSTOP,4,2,238,32,window_,reinterpret_cast<HMENU>(2),cls.hInstance,nullptr);
        SendMessageW(button,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        ShowWindow(button,manager::playing?SW_SHOW:SW_HIDE);
        MoveWindow(contents_, 0, 36, client.right, client.bottom-36, TRUE);
    }

    void save(std::string_view state) const {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const auto temporary = std::filesystem::path(destination_.wstring() + L"." + std::to_wstring(pid_) + L".tmp");
        std::error_code error;
        std::filesystem::create_directories(destination_.parent_path(), error);
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << std::format("RONModBase / PID {} / {:04}-{:02}-{:02} {:02}:{:02}:{:02}\r\n", pid_,
            now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond)
            << state << "\r\n" << engine_ << report_.text;
        out.close();
        if (!out || !MoveFileExW(temporary.c_str(), destination_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(temporary, error);
            log_.write("Cannot save launcher status report");
        }
    }

    void refresh() {
        if (sequence_ && sequence_ == channel_->sequence && !stale_) return;
        const bool changed = activation::read(*channel_, pid_, sequence_, report_);
        if (!changed && stale_) return;
        stale_ = !changed;
        const auto banner = stale_ ? (german_ ? "Status veraltet" : "Status stale") :
            report_.warnings ? (german_ ? "Warnung: Lokale Optionen prüfen" : "Warning: Check local options") :
            (german_ ? "Live-Status" : "Live status");
        const auto title = L"RONModBase · " + manager::wide(banner) + L" · PID " + std::to_wstring(pid_);
        SetWindowTextW(window_, title.c_str());
        const auto top = SendMessageW(contents_, EM_GETFIRSTVISIBLELINE, 0, 0);
        SetWindowTextW(contents_, manager::wide(std::string(banner) + "\r\n" + engine_ + report_.text).c_str());
        if (!stale_ && !report_.warnings) SendMessageW(contents_, EM_LINESCROLL, 0, top);
        else FlashWindow(window_, TRUE);
    }

public:
    explicit SessionStatus(const std::filesystem::path& config, Log& log, bool laa)
        : destination_(config.parent_path() / L"logs" / L"last-start.txt"), log_(log),
          engine_(laa ? "Large Address Aware (LAA)\r\n\r\n" : "Standard (EE 2024)\r\n\r\n") {}
    ~SessionStatus() { if (window_) DestroyWindow(window_); }

    void connect(HANDLE process, DWORD pid, BootstrapRequest& request) {
        pid_ = pid;
        lobby_.connect(pid);
#ifdef RONMODBASE_LOAD_PROBE
        const auto size=xml_load_test::launch_monitor.size();
        const auto access=xml_load_test::launch_monitor.enabled() ? FILE_MAP_WRITE : FILE_MAP_READ;
#else
        constexpr DWORD size=sizeof(activation::Channel), access=FILE_MAP_READ;
#endif
        mapping_ = Handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, nullptr));
        if (mapping_) {
            auto* view=static_cast<activation::Channel*>(MapViewOfFile(mapping_.get(), access, 0, 0, size));
            channel_.reset(view);
#ifdef RONMODBASE_LOAD_PROBE
            if (view) xml_load_test::launch_monitor.attach(view,pid_);
#endif
        }
        HANDLE remote{};
        if (!channel_ || !DuplicateHandle(GetCurrentProcess(), mapping_.get(), process, &remote, 0,
                                          FALSE, DUPLICATE_SAME_ACCESS))
            throw std::runtime_error("Cannot create activation status channel");
        request.status_mapping = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(remote));
    }

    void failed(std::string_view diagnostic) {
        if (!channel_) return;
        activation::read(*channel_, pid_, sequence_, report_);
        if (report_.text.empty()) report_.text = diagnostic;
        save(german_ ? "Start abgebrochen" : "Startup refused");
    }

    void start() {
#ifdef RONMODBASE_LOAD_PROBE
        xml_load_test::launch_monitor.verify(channel_.get());
#endif
        if (!channel_) return;
        open();
        if (!contents_) throw std::runtime_error("Cannot create launcher status window");
        refresh();
        if (!sequence_ || report_.blocked || stale_) throw std::runtime_error("Missing or refused host confirmation");
        ShowWindow(window_, SW_SHOWNOACTIVATE);
    }

    bool wait(HANDLE process) {
        if (!channel_) return WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0;
        for (;;) {
            const auto code = MsgWaitForMultipleObjectsEx(1, &process, 400, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (code == WAIT_OBJECT_0) return true;
            if (code == WAIT_FAILED) return false;
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (lobby_.keyboard(message)) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            refresh();
            lobby_.refresh();
        }
    }

    bool confirmed() const noexcept { return channel_ && sequence_ && !stale_ && !report_.blocked; }

    void finish(DWORD code) {
        if (!channel_) return;
        lobby_.refresh();
        refresh();
#ifdef RONMODBASE_LOAD_PROBE
        xml_load_test::launch_monitor.finish(channel_.get(),log_,code,confirmed());
#endif
        save(std::string(activation::end_label(code, stale_, german_)) + " / Exit " + std::to_string(code));
    }
};
}
