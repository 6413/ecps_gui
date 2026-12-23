#pragma once

// Windows: the window stays on the monitor the user has it on.
// A monitor turned off (or a TV / second screen asleep) changes the display setup, and Windows moves its windows to
// the primary one, a minimized window's place too: it then came up on the main screen when it was opened again.
// This keeps where the window was (its place and which monitor) while the setup is steady. It is put back when it
// comes up from minimized on another monitor, and when its monitor is there again, however long that was off.
// A minimized window is left alone until the user opens it.
// Nothing is asked from Windows every frame: its messages say when the window or the monitors changed, only then it looks

#if defined(_WIN32)
#include <windows.h>
#include <atomic>
#include <chrono>
#include <string>

struct window_monitor_keeper_t {
  // every frame with the main window, returns at once when nothing happened
  void tick(HWND window) {
    if (!window) {
      return;
    }
    if (window != hooked) {
      hooked = window;
      listener = this;
      next_proc = (WNDPROC)GetWindowLongPtrW(window, GWLP_WNDPROC);
      SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)on_message);
      changed = true;
    }
    bool look = changed.exchange(false);
    if (!look && !settle_pending) {
      return;
    }
    auto now = std::chrono::steady_clock::now();
    // for a few seconds after a change also without a message: monitors come back one by one and slowly
    if (!look && now < next_look) {
      return;
    }
    next_look = now + std::chrono::milliseconds(100);
    bool display = display_changed.exchange(false);
    int monitors = GetSystemMetrics(SM_CMONITORS);
    if (display || monitors != monitor_count) {
      // what the window does now is Windows moving it, not the user
      if (monitor_count != 0) {
        settle_until = now + std::chrono::seconds(3);
        settle_pending = true;
      }
      monitor_count = monitors;
    }
    if (IsIconic(window)) {
      minimized = true;
      settle_pending = false; // the next message is when it is opened
      return;
    }
    if (minimized) {
      minimized = false;
      settle_until = (std::max)(settle_until, now + std::chrono::milliseconds(500));
      settle_pending = true;
    }
    RECT rect{};
    HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
    if (!GetWindowRect(window, &rect)) {
      return;
    }
    bool settling = now < settle_until;
    settle_pending = settling;
    // once per monitor (a dragged window sends many messages), and again while the setup changes
    if (monitor != id_of || settling) {
      id_of = monitor;
      id = monitor_id(monitor);
    }
    if (have_saved && (settling || away)) {
      if (id == saved_id) {
        away = false;
        if (settling) {
          return;
        }
      }
      else if (HMONITOR home = find_monitor(saved_id)) {
        put_back(window, home);
        away = false;
        return;
      }
      else {
        // its monitor is off: waited for, unless the user moves the window themselves meanwhile
        if (settling) {
          away = true;
          away_rect = rect;
          return;
        }
        if (EqualRect(&rect, &away_rect)) {
          return;
        }
        away = false;
      }
    }
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!id.empty() && GetWindowPlacement(window, &placement)) {
      saved = placement;
      saved_rect = rect;
      saved_id = id;
      have_saved = true;
    }
  }

private:
  // before the window's own handling (imgui's, then glfw's), which all still get every message
  static LRESULT CALLBACK on_message(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_DISPLAYCHANGE) {
      listener->display_changed = true;
      listener->changed = true;
    }
    else if (message == WM_WINDOWPOSCHANGED) {
      listener->changed = true; // moved, sized, minimized or opened again
    }
    return CallWindowProcW(next_proc, window, message, w, l);
  }

  // the monitor itself where Windows tells it: the names (DISPLAY1, DISPLAY2) can change places when one is turned off
  static std::wstring monitor_id(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) {
      return {};
    }
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    if (EnumDisplayDevicesW(info.szDevice, 0, &device, EDD_GET_DEVICE_INTERFACE_NAME) && device.DeviceID[0]) {
      return device.DeviceID;
    }
    return info.szDevice;
  }

  static HMONITOR find_monitor(const std::wstring& id) {
    struct find_t { const std::wstring* id; HMONITOR found = nullptr; } find{&id};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
      auto* f = (find_t*)data;
      if (monitor_id(monitor) == *f->id) {
        f->found = monitor;
        return FALSE;
      }
      return TRUE;
    }, (LPARAM)&find);
    return find.found;
  }

  void put_back(HWND window, HMONITOR home) {
    if (saved.showCmd != SW_SHOWMAXIMIZED) {
      // not raised or activated by the move
      SetWindowPos(window, nullptr, saved_rect.left, saved_rect.top, saved_rect.right - saved_rect.left,
        saved_rect.bottom - saved_rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
      return;
    }
    // a maximized window goes to the monitor its unmaximized place is on, which can be another one than it was
    // maximized on
    WINDOWPLACEMENT placement = saved;
    MONITORINFO info{sizeof(info)};
    RECT& normal = placement.rcNormalPosition;
    if (MonitorFromRect(&normal, MONITOR_DEFAULTTONEAREST) != home && GetMonitorInfoW(home, &info)) {
      LONG width = (std::min)(normal.right - normal.left, info.rcWork.right - info.rcWork.left);
      LONG height = (std::min)(normal.bottom - normal.top, info.rcWork.bottom - info.rcWork.top);
      normal.left = info.rcWork.left + (info.rcWork.right - info.rcWork.left - width) / 2;
      normal.top = info.rcWork.top + (info.rcWork.bottom - info.rcWork.top - height) / 2;
      normal.right = normal.left + width;
      normal.bottom = normal.top + height;
    }
    // already maximized, on the wrong monitor: it only moves when it is unmaximized first
    if (IsZoomed(window)) {
      placement.showCmd = SW_SHOWNOACTIVATE;
      SetWindowPlacement(window, &placement);
    }
    placement.showCmd = SW_SHOWMAXIMIZED;
    SetWindowPlacement(window, &placement);
  }

  static inline window_monitor_keeper_t* listener = nullptr;
  static inline WNDPROC next_proc = nullptr;
  HWND hooked = nullptr;
  std::atomic<bool> changed{false};
  std::atomic<bool> display_changed{false};
  bool settle_pending = false;
  int monitor_count = 0;
  bool minimized = false;
  HMONITOR id_of = nullptr;
  std::wstring id;
  std::chrono::steady_clock::time_point next_look{};
  bool have_saved = false;
  WINDOWPLACEMENT saved{sizeof(WINDOWPLACEMENT)};
  RECT saved_rect{};
  std::wstring saved_id;
  // its monitor is off and Windows moved the window to another
  bool away = false;
  RECT away_rect{};
  std::chrono::steady_clock::time_point settle_until{};
};
#endif
