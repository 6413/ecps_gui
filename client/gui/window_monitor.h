#pragma once

// Windows: a monitor turned off or on (or a TV / second screen woken up) changes the display setup, and Windows
// moves the windows of a monitor that went away to the primary one. They stayed there when it came back: ECPS
// jumped to the main screen whenever the other one went to sleep. This keeps where the window was (its placement and
// which monitor, by name) while the setup is steady, and for a while after the setup changes puts the window back
// as soon as that monitor is there again.

#if defined(_WIN32)
#include <windows.h>
#include <chrono>
#include <string>

struct window_monitor_keeper_t {
  // every frame with the main window
  void tick(HWND window) {
    if (!window) {
      return;
    }
    int monitors = GetSystemMetrics(SM_CMONITORS);
    auto now = std::chrono::steady_clock::now();
    if (monitors != monitor_count) {
      if (monitor_count != 0 && have_saved) {
        // the setup changed: what the window does now is Windows moving it, not the user. Watched for a while,
        // monitors come back one by one and slowly (a TV taking seconds to wake)
        restore_until = now + std::chrono::seconds(20);
      }
      monitor_count = monitors;
    }
    if (now < restore_until) {
      if (put_back(window)) {
        restore_until = {};
      }
      return;
    }
    if (IsIconic(window)) {
      return;
    }
    WINDOWPLACEMENT placement{sizeof(placement)};
    std::wstring device = monitor_name(MonitorFromWindow(window, MONITOR_DEFAULTTONULL));
    if (!device.empty() && GetWindowPlacement(window, &placement)) {
      saved = placement;
      saved_device = device;
      have_saved = true;
    }
  }

private:
  static std::wstring monitor_name(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) {
      return {};
    }
    return info.szDevice;
  }

  // true once the window is on its monitor again (put back now, or it never left)
  bool put_back(HWND window) {
    if (monitor_name(MonitorFromWindow(window, MONITOR_DEFAULTTONULL)) == saved_device) {
      return true;
    }
    struct find_t { const std::wstring* name; bool found = false; } find{&saved_device};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
      auto* f = (find_t*)data;
      if (monitor_name(monitor) == *f->name) {
        f->found = true;
        return FALSE;
      }
      return TRUE;
    }, (LPARAM)&find);
    if (!find.found) {
      return false;
    }
    WINDOWPLACEMENT placement = saved;
    // shown as it is now (not raised or activated by the move)
    placement.showCmd = IsZoomed(window) || saved.showCmd == SW_SHOWMAXIMIZED ? saved.showCmd : SW_SHOWNOACTIVATE;
    SetWindowPlacement(window, &placement);
    return true;
  }

  int monitor_count = 0;
  bool have_saved = false;
  WINDOWPLACEMENT saved{sizeof(WINDOWPLACEMENT)};
  std::wstring saved_device;
  std::chrono::steady_clock::time_point restore_until{};
};
#endif
