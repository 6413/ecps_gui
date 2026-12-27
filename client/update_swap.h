#pragma once

// An update without the window going away (Windows). The new version starts beside the old one, with its window hidden,
// and gets everything ready that takes long: the graphics, the video encoder and decoders, the first picture. The old
// one works on meanwhile. Then:
//   new: ready   it only needs the session now
//   old: go      the session is written down. With "stay" (since v1.2.99) the old one stays in its channel and works on
//                until "shown"; without, it let go of the server and its window keeps the last picture
//   new: shown   it is in the channel too and has a picture, its window is on the screen: the old one ends
//   new: shares  its own share runs, or there is none (since v1.3.2): one that stays shares until then
// The new one is started as "ecps.exe --swap=<process id of the old one>". When it ends or hangs before "ready" the old
// one just goes on. Used by the old version's updater.h and the new version's ecps_threads.cpp, tests/windows/swap.cpp

#if defined(_WIN32)

#include <windows.h>
#include <string>
#include <chrono>
#include <cstdlib>
#include <string_view>

struct update_swap_t {
  using clock_t = std::chrono::steady_clock;
  enum class state_e { none, starting, ready, failed };

  update_swap_t() = default;
  update_swap_t(const update_swap_t&) = delete;
  update_swap_t& operator=(const update_swap_t&) = delete;
  ~update_swap_t() { close(); }

  // ---- the old version ----

  bool start(const std::wstring& exe, const std::wstring& folder, std::chrono::milliseconds longest = std::chrono::seconds(20)) {
    close();
    DWORD id = GetCurrentProcessId();
    for (int i = 0; i < events; ++i) {
      // made new: one left by a try before would already be set
      event[i] = CreateEventW(nullptr, TRUE, FALSE, name(id, i).c_str());
      if (!event[i]) {
        close();
        return false;
      }
      ResetEvent(event[i]);
    }
    std::wstring command = L"\"" + exe + L"\" --swap=" + std::to_wstring(id);
    STARTUPINFOW si {};
    si.cb = sizeof(si);
    // shown without being activated, where Windows lets the starter choose
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.empty() ? nullptr : folder.c_str(), &si, &pi)) {
      close();
      return false;
    }
    CloseHandle(pi.hThread);
    other = pi.hProcess;
    until = clock_t::now() + longest;
    return true;
  }
  // looked at once a frame while an update waits for it, never else
  state_e state() const {
    if (!other) {
      return state_e::none;
    }
    if (is_set(ready_event)) {
      return is_gone() ? state_e::failed : state_e::ready;
    }
    return is_gone() || clock_t::now() > until ? state_e::failed : state_e::starting;
  }
  // stays: this one works on in its channel until the new one shows
  void go(bool stays = false) {
    if (stays) {
      SetEvent(event[stay_event]);
    }
    SetEvent(event[go_event]);
  }
  bool is_shown() const { return is_set(shown_event); }
  bool is_sharing() const { return is_set(shares_event); }
  // false: the new version ended or did not come to it
  bool wait_shown(std::chrono::milliseconds longest) const {
    HANDLE any[] = {event[shown_event], other};
    return WaitForMultipleObjects(2, any, FALSE, (DWORD)longest.count()) == WAIT_OBJECT_0;
  }
  // the one this started, nothing else
  void end_new() {
    if (other && event[0]) {
      TerminateProcess(other, 1);
      WaitForSingleObject(other, 2000);
    }
    close();
  }

  // ---- the new version ----

  static constexpr std::string_view argument = "--swap=";
  // false: that one is gone already, this is a start like any other
  bool open(std::string_view old_process) {
    close();
    DWORD id = (DWORD)std::strtoul(std::string(old_process).c_str(), nullptr, 10);
    other = id ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr;
    for (int i = 0; other && i < events; ++i) {
      event[i] = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name(id, i).c_str());
      if (!event[i] && i < stay_event) { // older versions don't have the last ones
        close();
      }
    }
    return other != nullptr;
  }
  bool active() const { return other != nullptr; }
  // says it is ready and waits for the session, also when the old version ends instead of answering
  void wait_go(std::chrono::milliseconds longest) {
    SetEvent(event[ready_event]);
    HANDLE any[] = {event[go_event], other};
    WaitForMultipleObjects(2, any, FALSE, (DWORD)longest.count());
  }
  // after wait_go: it is still in its channel
  bool old_stays() const { return is_set(stay_event); }
  void shown() { SetEvent(event[shown_event]); }
  // v1.3.0 and v1.3.1 stay too, but open a second channel of the same name once their own has another host
  bool old_gives_host() const { return event[shares_event] != nullptr; }
  void shares() {
    if (event[shares_event]) {
      SetEvent(event[shares_event]);
    }
  }
  // ---- both: the windows ----

  // the other version's window on the screen (its largest, it has no other big ones), null when it shows none
  HWND other_window() const {
    struct search_t { DWORD process; HWND found; LONG64 size; } search {other ? GetProcessId(other) : 0, nullptr, 0};
    if (search.process) {
      EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& s = *(search_t*)data;
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        RECT r;
        if (process == s.process && IsWindowVisible(window) && !GetWindow(window, GW_OWNER) && GetWindowRect(window, &r)) {
          LONG64 size = (LONG64)(r.right - r.left) * (r.bottom - r.top);
          if (size > s.size) {
            s.found = window;
            s.size = size;
          }
        }
        return TRUE;
      }, (LPARAM)&search);
    }
    return search.found;
  }
  // Right under the old window: it hides and this one is there, whatever lies over or under them. Windows puts a new
  // window over all others, one that covered a part of the old one was suddenly behind. False: left where it is
  static bool place_under(HWND own, HWND old) {
    if (!own || !old || own == old || (GetWindowLongPtrW(old, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
      return false;
    }
    return SetWindowPos(own, old, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != 0;
  }

  bool is_gone() const { return !other || WaitForSingleObject(other, 0) == WAIT_OBJECT_0; }

  void close() {
    for (auto& e : event) {
      if (e) {
        CloseHandle(e);
      }
      e = nullptr;
    }
    if (other) {
      CloseHandle(other);
    }
    other = nullptr;
  }

private:
  enum { ready_event, go_event, shown_event, stay_event, shares_event, events };
  static std::wstring name(DWORD id, int i) {
    static constexpr const wchar_t* names[events] = {L"ready", L"go", L"shown", L"stay", L"shares"};
    return L"Local\\ecps_swap_" + std::to_wstring(id) + L"_" + names[i];
  }
  bool is_set(int i) const { return event[i] && WaitForSingleObject(event[i], 0) == WAIT_OBJECT_0; }

  HANDLE event[events] {};
  HANDLE other = nullptr; // the other version's process
  clock_t::time_point until;
};

// the new version's side: opened in main, used until its window is on the screen and the old one is gone
inline update_swap_t& update_swap() {
  static update_swap_t swap;
  return swap;
}

#endif
