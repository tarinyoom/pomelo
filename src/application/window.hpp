#pragma once

#include <windows.h>

namespace application {

// Owns the window and the Dear ImGui context. The renderer must be destroyed first.
class Window {
public:
    Window();
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] HWND native_window() const;
    [[nodiscard]] bool poll_events(float& orbit_dx, float& orbit_dy);
    [[nodiscard]] bool minimized() const;
    void delay(unsigned milliseconds) const;

private:
    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle_message(HWND, UINT, WPARAM, LPARAM);

    HWND window_{};
    HINSTANCE instance_{};
    DPI_AWARENESS_CONTEXT previous_dpi_{};
    bool registered_{};
    bool gui_context_{};
    bool gui_platform_{};
    bool closed_{};
    bool orbiting_{};
    POINT last_mouse_{};
    float orbit_dx_{}, orbit_dy_{};
};

} // namespace application
