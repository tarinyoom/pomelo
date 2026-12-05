#include "application/window.hpp"

#include <windowsx.h>

#include "imgui.h"
#include "backends/imgui_impl_win32.h"

#include <stdexcept>
#include <string>
#include <utility>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {
constexpr wchar_t window_class[] = L"PomeloMainWindow";

std::runtime_error last_error(const char* operation) {
    return std::runtime_error(std::string(operation) + " failed (" + std::to_string(GetLastError()) + ")");
}
}

application::Window::Window() {
    instance_ = GetModuleHandleW(nullptr);
    previous_dpi_ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        WNDCLASSW type{};
        type.lpfnWndProc = procedure;
        type.hInstance = instance_;
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        type.lpszClassName = window_class;
        if (!RegisterClassW(&type)) throw last_error("RegisterClassW");
        registered_ = true;

        constexpr DWORD style = WS_OVERLAPPEDWINDOW;
        const UINT dpi = GetDpiForSystem();
        RECT rect{0, 0, MulDiv(1440, dpi, 96), MulDiv(900, dpi, 96)};
        if (!AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi))
            throw last_error("AdjustWindowRectExForDpi");
        window_ = CreateWindowExW(0, window_class, L"Pomelo", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
            nullptr, nullptr, instance_, this);
        if (!window_) throw last_error("CreateWindowExW");

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        gui_context_ = true;
        ImGui::GetIO().IniFilename = nullptr;
        gui_platform_ = ImGui_ImplWin32_Init(window_);
        if (!gui_platform_) throw std::runtime_error("Cannot initialize Dear ImGui Win32 backend");
        ShowWindow(window_, SW_SHOW);
    } catch (...) {
        if (gui_context_) ImGui::DestroyContext();
        if (window_) DestroyWindow(window_);
        if (registered_) UnregisterClassW(window_class, instance_);
        if (previous_dpi_) SetThreadDpiAwarenessContext(previous_dpi_);
        throw;
    }
}

application::Window::~Window() {
    if (gui_platform_) {
        ImGui_ImplWin32_Shutdown();
        gui_platform_ = false;
    }
    if (gui_context_) ImGui::DestroyContext();
    if (window_) DestroyWindow(window_);
    if (registered_) UnregisterClassW(window_class, instance_);
    if (previous_dpi_) SetThreadDpiAwarenessContext(previous_dpi_);
}

LRESULT CALLBACK application::Window::procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* window_owner = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window_owner));
    }
    auto* owner = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return owner ? owner->handle_message(window, message, w, l)
                 : DefWindowProcW(window, message, w, l);
}

LRESULT application::Window::handle_message(HWND window, UINT message, WPARAM w, LPARAM l) {
    const LRESULT gui_handled = gui_platform_ ? ImGui_ImplWin32_WndProcHandler(window, message, w, l) : 0;
    switch (message) {
    case WM_CLOSE:
        // Keep the HWND alive until the renderer has released its swapchain.
        closed_ = true;
        return 0;
    case WM_LBUTTONDOWN:
        orbiting_ = !gui_platform_ || !ImGui::GetIO().WantCaptureMouse;
        last_mouse_ = POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        return 0;
    case WM_MOUSEMOVE:
        if (orbiting_ && (w & MK_LBUTTON)) {
            const POINT mouse{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const float scale = 96.f / static_cast<float>(GetDpiForWindow(window));
            orbit_dx_ += static_cast<float>(mouse.x - last_mouse_.x) * scale;
            orbit_dy_ += static_cast<float>(mouse.y - last_mouse_.y) * scale;
            last_mouse_ = mouse;
        }
        break;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
    case WM_KILLFOCUS:
        orbiting_ = false;
        break;
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(l);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
            suggested->right - suggested->left, suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        break;
    }
    }
    if (gui_handled) return gui_handled;
    return DefWindowProcW(window, message, w, l);
}

HWND application::Window::native_window() const { return window_; }

bool application::Window::poll_events(float& orbit_dx, float& orbit_dy) {
    MSG message{};
    while (!closed_ && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(message.wParam)); // Preserve the hosting thread's quit.
            closed_ = true;
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    orbit_dx = std::exchange(orbit_dx_, 0.f);
    orbit_dy = std::exchange(orbit_dy_, 0.f);
    return !closed_;
}

bool application::Window::minimized() const { return IsIconic(window_) != FALSE; }
void application::Window::delay(unsigned milliseconds) const { Sleep(milliseconds); }
