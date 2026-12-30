#pragma once

// "Check for updates" and, on Linux, "Update".
//  - the check only runs when the button is pressed. A Nix build knows the ecps_gui and fan commits it was
//    made from (ECPS_BUILD_INFO) and asks GitHub for the newest commit of each, so any push to either one
//    is an update. Without that (Windows, a dev build) it downloads client/version.h from the main branch
//    and compares the number. Nothing is sent but those requests
//  - updating (Linux, the Nix package) can't replace the binary, it is in the read-only store. Instead
//    `nix build` of the flake runs in the background, and when it finishes the new build, with the newest
//    fan, starts beside this one and takes its place (update_swap.h). When that fails this one becomes the new build. The result is linked as
//    ecps_update_result next to the settings, which keeps the build from being garbage collected.
//    Progress is written to ecps_update.log. The next start of the installed one opens that newer build
//    (nix/start.sh), so an update also stays when ECPS was installed with `nix profile add`
//  - Windows: the newest GitHub release (prereleases too) is compared with ecps_version. Update downloads its
//    .7z/.zip with the curl.exe and tar.exe Windows has, copies the client folder over the folder this exe is in
//    (the user's own files like config.json are kept), and restarts. The running exe can't be overwritten, so it is
//    renamed to *.update_old first and deleted on the next start

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "update_package.h"
#if defined(_WIN32)
  #include "update_signature.h"
#endif

#if !defined(_WIN32)
  #include <unistd.h>
#else
  #include <windows.h>
  #include <dwmapi.h>
  #pragma comment(lib, "dwmapi.lib")
#endif

#include "version_decl.h"
#include "log_capture.h"
#include "update_swap.h"

struct updater_t {
  enum class state_e : std::uint8_t { idle, checking, up_to_date, available, failed, building, ready, build_failed };

  static constexpr const char* version_url = "https://raw.githubusercontent.com/6413/ecps_gui/main/client/version.h";
  // the newest releases with their notes: the Windows check reads its download from it, and both the update and the
  // restart after it list what changed from them. 30, so a few missed updates still show all their notes
  static constexpr const char* releases_url = "https://api.github.com/repos/6413/ecps_gui/releases?per_page=30";

  // one release's notes, a line each
  struct release_notes_t {
    std::string version;
    std::vector<std::string> lines;
  };
  static constexpr const char* flake_ref = "github:6413/ecps_gui#ecps";
  static constexpr const char* ready_file = "ecps_update.ready";
  static constexpr const char* failed_file = "ecps_update.failed";
  static constexpr const char* log_file = "ecps_update.log";
  // what nix writes while it builds, as JSON lines: the sizes downloaded come from it, the readable lines of it go
  // to log_file
  static constexpr const char* nix_progress_file = "ecps_update.json";
  // written just before the restart, the new process reads it to say it was updated and from what
  static constexpr const char* restarted_file = "ecps_update.restarted";
  // where the session was before the update, written only when the restart comes from the Update button
  static constexpr const char* state_file = "ecps_update.state";

  // set by the UI: JSON of what the new process should pick up again (channels, tab, switches)
  std::function<std::string()> collect_state;
  // set by the app: lets go of the GPU (the video encoder and decoder) and the audio devices before the old process
  // ends. Killed with them open, the NVIDIA driver had to tear them down itself and reset its video engine, which can
  // freeze or crash a game running on the same GPU. Windows calls it once the new version is started, Linux just
  // before it replaces itself
  std::function<void()> before_restart;
  // The new version takes over while this one is still open (update_swap.h): the settings that are only written
  // now and then, and letting go of the server
  std::function<void()> save_settings;
  std::function<void()> leave_server;
  // the new version can join beside this one (gui_session.cpp)
  std::function<bool()> can_stay;
  std::function<void()> stop_sound;
  // "go" was said and this one works on until the new one shows. It joins and opens no channels anymore
  std::atomic<bool> staying {false};
  // the new version has the window and the voice, this one only shares on until that one does
  bool only_shares = false;

  static constexpr bool can_install = true;
  static constexpr bool windows =
#if defined(_WIN32)
    true;
#else
    false;
#endif

  std::atomic<state_e> state{state_e::idle};

  // A package that is not the Nix one (the Arch PKGBUILD writes "installer=pacman" into build-info) is updated by its
  // own package manager: the commit check still runs, "Update now" (a nix build) is not offered
  static std::string installer() {
    return build_info("installer");
  }
  // in a browser: the server it came from updates it, opening it again gets the new one. Never by itself, a call or a
  // share would end
  static constexpr bool from_server = !fan::can_start_programs;
  static bool self_updates() {
    return can_install && !from_server && installer().empty();
  }

  std::string latest();

  std::string error();

  // what this build is, and so what an update check compares: commits from a Nix build, else the number
  std::string build_label();

  // "ecps 74e2526, fan 54624b9" of this build, empty when it doesn't know its commits
  std::string build_short();

  // after an update restart: the window that was in front before it (a game), and until when it is given back
  std::uintptr_t refocus_window = 0;
  std::chrono::steady_clock::time_point refocus_until;
  // when this version started after an update restart (zero otherwise)
  std::chrono::steady_clock::time_point restarted_at;
  // Linux: whether the window has the focus, and minimizing it. Wayland gives a new window the focus and a program
  // can't refuse it, so after an update it is minimized when it didn't have the focus before (a game did)
  std::function<bool()> window_focused;
  std::function<void()> minimize_window;
  std::function<bool()> keeps_place; // the new window comes up where this one is, without taking the focus (KDE)
  bool minimize_after_restart = false;
  // this program's window, known from the first frame on (the restart saves whether it was in front)
  std::uintptr_t own_hwnd = 0;
  // the window was in front on its monitor before the update restart: the new one is put in front there again,
  // without taking the focus (a game on another monitor keeps it)
  bool raise_after_restart = false;
  std::uintptr_t old_window = 0; // of the version before, this one's window was put right under it
  int raises_done = 0;
  std::chrono::steady_clock::time_point raised_at;

#if defined(_WIN32)
  // nothing else covers this window: no visible window above it in the stacking order overlaps it. Windows that
  // stay on top of everything (the taskbar, overlays) and hidden ones (cloaked by Windows) don't count
  // the first window above this one that covers part of it, null when none does
  static HWND covering_window(HWND own) {
    RECT own_rect;
    if (!own || !GetWindowRect(own, &own_rect)) {
      return nullptr;
    }
    for (HWND above = GetWindow(own, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
      if (!IsWindowVisible(above) || IsIconic(above)) {
        continue;
      }
      LONG_PTR ex = GetWindowLongPtrW(above, GWL_EXSTYLE);
      if (ex & WS_EX_TOPMOST) {
        continue;
      }
      DWORD cloaked = 0;
      if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        continue;
      }
      RECT r, overlap;
      if (GetWindowRect(above, &r) && IntersectRect(&overlap, &r, &own_rect) &&
        (overlap.right - overlap.left) > 8 && (overlap.bottom - overlap.top) > 8) {
        return above;
      }
    }
    return nullptr;
  }

  static bool is_in_front_on_its_monitor(HWND own) {
    return own && IsWindowVisible(own) && !IsIconic(own) && !covering_window(own);
  }

  // "class 'Chrome_WidgetWin_1', title 'x'": for the log, which window went over this one
  static std::string describe_window(HWND window) {
    char class_name[128] = {};
    char title[128] = {};
    GetClassNameA(window, class_name, sizeof(class_name));
    GetWindowTextA(window, title, sizeof(title));
    return std::string("class '") + class_name + "', title '" + title + "'";
  }

  // in front of the other normal windows, not activated: on top for a moment, then back to normal
  static void raise_without_focus(HWND own) {
    const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    SetWindowPos(own, HWND_TOPMOST, 0, 0, 0, 0, flags);
    SetWindowPos(own, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
  }
#endif

  // every frame, with this program's window: if the update's new window took the focus from the game, the game
  // gets it back, once. Clicking this window later keeps it
  void refocus_after_update(std::uintptr_t own_window);

  // text for a few seconds after the program restarted itself into an update, empty otherwise
  std::string update_notice();

  void check();

  // Linux: build the new release in the background
  void start_update();

  // Looks for updates on its own: a few seconds after the start, then every 5 seconds. That uses requests GitHub doesn't
  // count against the 60 an hour its API allows without an account (the API is what check() reads); only when one
  // of them shows something new does the full check() run. A background look that fails changes nothing on screen
  void auto_check();

  // when the window's contents began to be made for this frame, for the log's slow frames after an update
  std::chrono::steady_clock::time_point contents_from{};

  // GUI thread, every frame: cheap, looks at the two files once a second while a build runs
  void tick();

  // the pause between a finished update and the restart into it: time for the toast's "Later". It was 8 s, the
  // biggest part of the time the window was away for an update
  static constexpr std::chrono::milliseconds restart_delay{3000};
  // "Later" on the update toast: no restart until Restart now (or the next start, which is the new build anyway)
  std::atomic<bool> held{false};
  bool told_waiting_focus = false;
  // seconds until the restart, 0 once due
  int seconds_to_restart();
  // how much of that time is left, 1 to 0
  float restart_time_left();

  // Linux: a new window can take the focus from what is in front, a game, and on Wayland it opens on the screen and
  // desktop one is working on, not where this one is. So the restart waits for the window to be in front again. Not
  // with KDE on Wayland, which puts it in this one's place (fan's window_t::take_place_of)
  bool waits_for_focus() const;

  // GUI thread, every frame: a finished build restarts the program into itself after a short pause
  void tick_restart();

  update_swap_t swap;
  int swaps_again = 0;
  std::chrono::steady_clock::time_point stay_until;
  std::string settings_were;

  static std::string settings_now() {
    std::string all;
    for (const char* name : {"config.json", "fan_settings.json"}) {
      std::ifstream in(name, std::ios::binary);
      all.append(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      all += '\n';
    }
    return all;
  }
  void write_marker() {
    std::ofstream marker(restarted_file, std::ios::trunc);
  #if defined(_WIN32)
    marker << "v" << ecps_version << '\n';
    // an update restarts in the background, often during a game: the new version hands the focus back to it
    marker << (std::uintptr_t)GetForegroundWindow() << '\n';
    // in front on its monitor (other windows behind it, a game on another monitor): the new one comes up in front
    marker << (is_in_front_on_its_monitor((HWND)own_hwnd) ? "1" : "0") << '\n';
  #else
    // what we were, for the "Updated from ... to ..." line the new process shows
    std::string was = build_short();
    marker << (was.empty() ? std::string("v") + ecps_version : was) << "\n\n";
    bool focused = window_focused && window_focused();
    marker << (focused ? "1" : "0") << '\n';
    fan::print(std::string("update: the window ") + (focused ? "has" : "does not have") + " the focus");
  #endif
  }
  void write_state() {
    if (!collect_state) {
      return;
    }
    std::string text = collect_state();
    if (!text.empty()) {
      std::ofstream out(state_file, std::ios::trunc);
      out << text;
    }
  }
#if defined(_WIN32)
  // one window takes the other's place: without Windows' own opening and closing animation, that looked like a restart
  static void window_animation(std::uintptr_t window, bool on) {
    BOOL off = !on;
    DwmSetWindowAttribute((HWND)window, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
  }
  // Cloaked, a window is there and draws, but isn't on the screen. The new version's window opens this way: shown
  // right after its first picture, it was empty for one refresh, seen as a flicker over the old window
  static void window_cloak(std::uintptr_t window, bool on) {
    BOOL cloak = on;
    DwmSetWindowAttribute((HWND)window, DWMWA_CLOAK, &cloak, sizeof(cloak));
    if (!on) {
      DwmFlush(); // on the screen when this returns
    }
  }
  static void print_place(const char* which, std::uintptr_t window) {
    RECT r {};
    GetWindowRect((HWND)window, &r);
    fan::print("update: the " + std::string(which) + " window is at " + std::to_string(r.left) + ", " + std::to_string(r.top) + ", " +
      std::to_string(r.right - r.left) + "x" + std::to_string(r.bottom - r.top));
  }
  // the new version, once the old one it took over from has ended: its files could not be removed while it ran
  static void old_version_gone(std::uintptr_t own_window) {
    window_animation(own_window, true);
    cleanup_windows();
  }
#else
  // nothing of it on Linux: a hidden window there is really not on the screen, and no window knows its place
  static void window_animation(std::uintptr_t, bool) {}
  static void window_cloak(std::uintptr_t, bool) {}
  static void print_place(const char*, std::uintptr_t) {}
  static void old_version_gone(std::uintptr_t) {}
#endif
  // off the screen, it goes on drawing and sharing (Linux)
  std::function<void()> hide_window;
  // what is seen of an update in this, the old window: the longest pause of the window and of the watched picture while
  // the new version starts beside it, and how long after its start that was
  struct pause_t {
    std::chrono::steady_clock::time_point last{};
    double longest = 0, at = 0;
    void mark(std::chrono::steady_clock::time_point began) {
      auto now = std::chrono::steady_clock::now();
      auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
      if (last >= began && ms(last, now) > longest) {
        longest = ms(last, now);
        at = ms(began, last);
      }
      last = now;
    }
    std::string text() const {
      return std::to_string((int)longest) + " ms (" + std::to_string((int)at) + " ms after the start)";
    }
  };
  std::chrono::steady_clock::time_point swap_began{}, go_at{};
  pause_t window_pause, picture_pause;
  void picture_drawn() {
    if (swap_began != std::chrono::steady_clock::time_point{} && !only_shares) {
      picture_pause.mark(swap_began);
    }
  }
  // every frame while the new version gets ready beside this one
  void tick_swap() {
    auto now = swap.state();
    if (swap_began != std::chrono::steady_clock::time_point{} && !only_shares) {
      window_pause.mark(swap_began);
    }
    if (staying) {
      if (swap.is_shown() && !only_shares) {
        // both are there for a moment, so nothing is missing in between: the picture and the voice
        fan::print("update: longest pause in the old window while the new one started: the window " + window_pause.text() +
          ", the watched picture " + picture_pause.text() + ", go was said after " +
          std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(go_at - swap_began).count()) + " ms");
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        only_shares = true;
        if (stop_sound) {
          stop_sound();
        }
      #if defined(_WIN32)
        // the keyboard goes on to the new window, only this one may give it away
        if (GetForegroundWindow() == (HWND)own_hwnd) {
          if (HWND next = swap.other_window()) {
            SetForegroundWindow(next);
          }
        }
        ShowWindow((HWND)own_hwnd, SW_HIDE);
      #else
        if (hide_window) {
          hide_window();
        }
      #endif
        stay_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
      }
      if (only_shares) {
        if (swap.is_sharing() || swap.is_gone() || std::chrono::steady_clock::now() > stay_until) {
          end_after_swap();
        }
        return;
      }
      if (swap.is_gone() || std::chrono::steady_clock::now() > stay_until) {
        fan::print("update: the new version did not come into the channel, restarting into it");
        staying = false;
        swap.end_new();
        restart_at_once();
      }
      return;
    }
    if (held.load()) { // "Later" after all
      swap.end_new();
      std::error_code ec;
      std::filesystem::remove(restarted_file, ec);
      return;
    }
    if (now == update_swap_t::state_e::starting) {
      return;
    }
    if (now == update_swap_t::state_e::failed) {
      // two of them at once can be too much for the graphics card: once more with this one out of the way
      fan::print("update: the new version did not get ready beside this one, restarting into it");
      swap.end_new();
      restart_at_once();
      return;
    }
    if (save_settings) {
      save_settings();
    }
    if (settings_now() != settings_were && swaps_again < 2) {
      // it read them before that change (a muted microphone, a moved window) and would undo it
      ++swaps_again;
      fan::print("update: a setting changed meanwhile, the new version starts again with it");
      swap.end_new();
      restart();
      return;
    }
    fan::print("update: the new version is ready and takes over");
    window_animation(own_hwnd, false);
    print_place("old", own_hwnd);
    write_state();
    if (can_stay && can_stay()) {
      staying = true;
      go_at = std::chrono::steady_clock::now();
      stay_until = go_at + std::chrono::seconds(10);
      fan::print("update: this one stays in the channel until the new one shows");
      say_go(true);
      return;
    }
    if (leave_server) {
      leave_server();
    }
    say_go(false);
    if (before_restart) {
      before_restart();
    }
    // this window keeps its last picture until then
    if (swap.wait_shown(std::chrono::seconds(4))) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100)); // until the new window is really on the screen, a few refreshes: no hole between the two
    }
    else if (swap.is_gone()) {
      fan::print("update: the new version ended before its window was there, started again");
      write_marker();
      start_new_version();
    }
    end_now();
  }
  void say_go(bool stays) {
  #if defined(_WIN32)
    swap.go(stays);
  #else
    swap.go(stays, window_focused && window_focused());
  #endif
  }
  [[noreturn]] static void end_now() {
    log_capture().restore();
  #if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), 0);
  #endif
    std::_Exit(0);
  }
  void end_after_swap() {
    if (leave_server) {
      leave_server();
    }
    fan::print("update: the new version is there, this one ends");
    if (before_restart) {
      before_restart();
    }
    end_now();
  }
#if defined(_WIN32)
  bool start_new_version() {
    std::filesystem::path exe = exe_path();
    std::wstring command = L"\"" + exe.wstring() + L"\"";
    std::wstring dir = exe.parent_path().wstring();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    // shown without being activated, where Windows lets the starter choose
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.wstring().c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
      return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
  }
#else
  std::string new_program();
  // this process becomes the new version, only returns when that fails
  bool start_new_version();
#endif
  // this one ends first, its window is gone until the new one has its own
  void restart_at_once() {
    write_marker();
    write_state();
    fan::print("update: starting the new version, this one closes");
  #if !defined(_WIN32)
    if (before_restart) {
      before_restart();
    }
  #endif
    if (start_new_version()) {
      if (before_restart) {
        before_restart();
      }
      end_now();
    }
    std::error_code ec;
    std::filesystem::remove(restarted_file, ec);
    std::lock_guard<std::mutex> lock(mutex);
    error_text = "the update is installed, but the new version did not start. Start it by hand";
    state = state_e::build_failed;
  }

  // replaces this process with the new build. Only returns when that fails
  void restart();

  // "12.3 MB"
  static std::string size_text(std::uint64_t bytes);
  // how big the download of the update found is, empty when not known (the Nix one is known only once it runs)
  std::string download_size();

  // "Downloading 12.3 / 45.6 MB (27%)", "Installing", on Nix also "Compiling 40%"; empty before it knows anything
  std::string progress();

  // what the update found brings, for the About panel
  std::vector<release_notes_t> upcoming();
  // after an update restart: what it brought and from which version, for the "Changes" dialog until it is closed
  std::vector<release_notes_t> brought(std::string& from);
  // the About panel, when it opens: reads the releases' notes once. After an update restart the changes since the old
  // version, else the newest few up to this one
  void load_changes();
  std::atomic<bool> changes_requested{false};
  std::atomic<bool> changes_loaded{false};

private:
  // ---- reading nix's JSON log: each activity (a download, copying paths, a build) with how far it is
  struct nix_activity_t {
    int type = 0;
    std::uint64_t done = 0;
    std::uint64_t expected = 0;
  };
  std::unordered_map<std::uint64_t, nix_activity_t> nix_activities;
  std::uint64_t nix_read_at = 0;
  std::string nix_partial_line;
  int nix_compile_percent = -1;
  std::mutex nix_mutex;
  std::string nix_progress_text;

  void nix_reset_progress();

  // the new lines of the JSON log: the activities' progress, and what a person would read appended to log_file
  void nix_read_progress();

#if defined(_WIN32)
  // files the user changes, never overwritten by an update (copied only when missing)
  static bool is_user_file(const std::filesystem::path& rel) {
    static const char* names[] = {"config.json", "known_hosts", "fan_settings.json", "imgui.ini", "fan_log.txt", "ecps_log.txt", "ecps_log.prev.txt"};
    for (const char* n : names) {
      if (rel == n) {
        return true;
      }
    }
    return false;
  }

  std::string asset_url;
  std::atomic<std::uint64_t> asset_size{0};
  // the release's package of what changed from this version (empty: none, the full package is downloaded)
  std::string patch_url;
  std::atomic<std::uint64_t> patch_size{0};
  std::atomic<std::uint64_t> download_total{0}; // of the download going on: the small package or the full one
  std::atomic<std::uint64_t> downloaded{0};
  std::atomic<int> phase{0};

  static std::filesystem::path exe_path() {
    std::wstring buffer(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buffer.data(), (DWORD)buffer.size());
    buffer.resize(n);
    return std::filesystem::path(buffer);
  }

  static std::wstring system_tool(const wchar_t* name) {
    wchar_t dir[MAX_PATH];
    UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    return std::wstring(dir, n) + L"\\" + name;
  }

  // runs a program without a console window and waits; true when it exited with 0. on_wait runs every 200 ms
  static bool run_hidden(const std::wstring& program, std::wstring arguments, const std::function<void()>& on_wait = {}) {
    std::wstring command = L"\"" + program + L"\" " + arguments;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
      return false;
    }
    CloseHandle(pi.hThread);
    while (WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT) {
      if (on_wait) {
        on_wait();
      }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return code == 0;
  }

  // the newest release: its tag (without the "v") and its client archive. A release also carries the server
  // (ecps_server_v*.7z) and the piano recordings (ecps_piano.7z): the one named ecps_v* is taken, else the first
  // .7z/.zip that is neither of those
  // the release's "ecps_update_<from>_to_<to>.bin": what changed from the version running now
  static bool find_update_package(const std::string& body, const std::string& from, const std::string& to, std::string& url, std::uint64_t& size) {
    std::string name = "ecps_update_" + from + "_to_" + to + ".bin";
    for (std::size_t u = body.find("\"browser_download_url\""); u != std::string::npos; u = body.find("\"browser_download_url\"", u + 1)) {
      std::size_t open = body.find('"', body.find(':', u + 22) + 1);
      std::size_t close = open == std::string::npos ? open : body.find('"', open + 1);
      if (close == std::string::npos) {
        break;
      }
      std::string candidate = body.substr(open + 1, close - open - 1);
      if (candidate.size() > name.size() && candidate.compare(candidate.size() - name.size(), name.size(), name) == 0 &&
        candidate[candidate.size() - name.size() - 1] == '/') {
        url = candidate;
        std::size_t s = body.rfind("\"size\":", u);
        size = s != std::string::npos ? std::strtoull(body.c_str() + s + 7, nullptr, 10) : 0;
        return true;
      }
      // only the newest release's assets (the first tag in the list)
      if (body.find("\"tag_name\"", u) < body.find("\"browser_download_url\"", u + 1)) {
        break;
      }
    }
    return false;
  }

  static bool parse_release(const std::string& body, std::string& tag, std::string& url, std::uint64_t& size) {
    auto value_at = [&](std::size_t key_end) -> std::string {
      std::size_t colon = body.find(':', key_end);
      if (colon == std::string::npos) {
        return {};
      }
      std::size_t open = body.find('"', colon + 1);
      std::size_t close = open == std::string::npos ? open : body.find('"', open + 1);
      return close == std::string::npos ? std::string() : body.substr(open + 1, close - open - 1);
    };
    std::size_t at = body.find("\"tag_name\"");
    if (at == std::string::npos) {
      return false;
    }
    tag = value_at(at + 10);
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) {
      tag.erase(0, 1);
    }
    std::size_t end = body.find("\"tag_name\"", at + 10);
    int best_rank = 0;
    for (std::size_t u = body.find("\"browser_download_url\"", at); u != std::string::npos && u < end;
      u = body.find("\"browser_download_url\"", u + 1)) {
      std::string candidate = value_at(u + 22);
      auto ends = [&](const char* ext) {
        std::size_t n = std::strlen(ext);
        return candidate.size() > n && candidate.compare(candidate.size() - n, n, ext) == 0;
      };
      if (!ends(".7z") && !ends(".zip")) {
        continue;
      }
      std::string file = candidate.substr(candidate.find_last_of('/') + 1);
      int rank = file.rfind("ecps_v", 0) == 0 ? 2 :
        (file.rfind("ecps_server", 0) == 0 || file.rfind("ecps_piano", 0) == 0) ? 0 : 1;
      if (rank <= best_rank) {
        continue;
      }
      best_rank = rank;
      url = candidate;
      std::size_t s = body.rfind("\"size\":", u);
      size = (s != std::string::npos && s > at) ? std::strtoull(body.c_str() + s + 7, nullptr, 10) : 0;
    }
    return best_rank > 0 && !tag.empty();
  }

  // the download's "<url>.sig" says it is ours (update_signature.h). Always true while no key is set
  bool is_signed(const std::filesystem::path& file, const std::string& url) {
    if constexpr (!update_signature::enabled) {
      return true;
    }
    std::filesystem::path signature_path = file;
    signature_path += ".sig";
    fan::bytes_t data, signature;
    return run_hidden(system_tool(L"curl.exe"), L"-fsSL --max-time 60 -o \"" + signature_path.wstring() + L"\" \"" +
      std::filesystem::path(url + ".sig").wstring() + L"\"") &&
      update_package::read_file(file, data) && update_package::read_file(signature_path, signature) &&
      update_signature::verify(data, signature, update_signature::file_name(url), latest());
  }

  void fail_install(const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex);
    error_text = text;
    phase = 0;
    state = state_e::build_failed;
  }

  // background thread: download, unpack, copy over the exe's folder, then the GUI thread restarts
  void install_windows() {
    namespace fs = std::filesystem;
    std::error_code ec;
    // each step in the log, with the time the log file puts before every line: where an update's time goes
    fan::print("update: downloading " + latest() + " " + download_size());
    fs::path exe = exe_path();
    fs::path dir = exe.parent_path();
    fs::path work = dir / "ecps_update";
    fs::remove_all(work, ec);
    fs::create_directories(work / "unpacked", ec);
    std::string url, small_url;
    {
      std::lock_guard<std::mutex> lock(mutex);
      url = asset_url;
      small_url = patch_url;
    }
    // what changed only, when the release has it from this version: a few hundred KB. Anything that does not fit
    // (no package, a file changed by hand) and it is the full package as before
    fs::path source, new_exe;
    if (!small_url.empty()) {
      download_total = patch_size.load();
      fs::path package_path = work / "update.bin";
      bool got = run_hidden(system_tool(L"curl.exe"),
        L"-fsSL --max-time 600 -o \"" + package_path.wstring() + L"\" \"" + fs::path(small_url).wstring() + L"\"",
        [&] { std::error_code e; auto n = fs::file_size(package_path, e); if (!e) downloaded = n; });
      fan::bytes_t package;
      fs::path changed = work / "changed";
      if (got && is_signed(package_path, small_url) && update_package::read_file(package_path, package) && update_package::apply(package, dir, exe, changed)) {
        fan::print("update: downloaded only what changed (" + size_text(package.size()) + ")");
        source = changed;
        for (auto it = fs::directory_iterator(changed, ec); it != fs::directory_iterator(); it.increment(ec)) {
          if (update_package::is_client_exe(fs::relative(it->path(), changed, ec))) {
            new_exe = it->path();
          }
        }
      }
      else {
        fan::print("update: the small update did not fit, downloading the full package");
        fs::remove_all(changed, ec);
      }
    }
    if (source.empty()) {
    download_total = asset_size.load();
    downloaded = 0;
    fs::path archive = work / (url.size() > 3 && url.compare(url.size() - 3, 3, ".7z") == 0 ? "release.7z" : "release.zip");
    bool ok = run_hidden(system_tool(L"curl.exe"),
      L"-fsSL --max-time 1800 -o \"" + archive.wstring() + L"\" \"" + fs::path(url).wstring() + L"\"",
      [&] { std::error_code e; auto n = fs::file_size(archive, e); if (!e) downloaded = n; });
    if (!ok) {
      fail_install("downloading the update failed");
      return;
    }
    if (!is_signed(archive, url)) {
      fail_install("the update is not signed by its maker, nothing was installed");
      return;
    }
    fan::print("update: downloaded, unpacking");
    phase = 2;
    if (!run_hidden(system_tool(L"tar.exe"), L"-xf \"" + archive.wstring() + L"\" -C \"" + (work / "unpacked").wstring() + L"\"")) {
      fail_install("unpacking the update failed");
      return;
    }
    // the client folder: the one with the client exe in it, a folder named "client" preferred
    for (auto it = fs::recursive_directory_iterator(work / "unpacked", ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
      const fs::path& p = it->path();
      std::string name = p.filename().string();
      if (it->is_regular_file(ec) && p.extension() == ".exe" && name.rfind("ecps", 0) == 0) {
        if (source.empty() || p.parent_path().filename() == "client") {
          source = p.parent_path();
          new_exe = p;
        }
      }
    }
    if (source.empty()) {
      fail_install("the update has no ecps exe in it");
      return;
    }
    }
    // a file in use (this exe, a loaded dll) can't be overwritten but can be renamed
    auto replace = [&](const fs::path& from, const fs::path& to) -> bool {
      std::error_code e;
      if (fs::copy_file(from, to, fs::copy_options::overwrite_existing, e)) {
        return true;
      }
      fs::path old = to;
      old += ".update_old";
      for (int i = 1; fs::exists(old, e); ++i) {
        old = to;
        old += "." + std::to_string(i) + ".update_old";
      }
      e.clear();
      fs::rename(to, old, e);
      return !e && fs::copy_file(from, to, fs::copy_options::overwrite_existing, e);
    };
    for (auto it = fs::recursive_directory_iterator(source, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
      fs::path rel = fs::relative(it->path(), source, ec);
      // the exe keeps the name it has now, so shortcuts to it keep working
      fs::path target = it->path() == new_exe ? exe : dir / rel;
      if (it->is_directory(ec)) {
        fs::create_directories(target, ec);
        continue;
      }
      if (is_user_file(rel) && fs::exists(target, ec)) {
        continue;
      }
      if (!replace(it->path(), target)) {
        fail_install("could not replace " + rel.string() + ", is it open somewhere?");
        return;
      }
    }
    fs::remove_all(work, ec);
    fan::print("update: installed, restarting in 3 s");
    std::lock_guard<std::mutex> lock(mutex);
    phase = 0;
    restart_at = std::chrono::steady_clock::now() + restart_delay;
    state = state_e::ready;
  }

  // after an update: the renamed old files and the download
  static void cleanup_windows() {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir = exe_path().parent_path();
    fs::remove_all(dir / "ecps_update", ec);
    for (auto it = fs::recursive_directory_iterator(dir, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (it->path().extension() == ".update_old") {
        std::error_code e;
        fs::remove(it->path(), e);
      }
    }
  }
#endif

  // the Nix package writes "ecps=<commit>" and "fan=<commit>" lines and points ECPS_BUILD_INFO at the file
  // The wrapper sets ECPS_BUILD_INFO, but the file is found without it too: next to the executable in the
  // Nix store (libexec/ecps -> share/ecps/build-info), or linked into the working directory by the wrapper
  static std::string build_info_path();

  static std::string build_info(const std::string& key);

  // a full git commit id: 40 hex digits. "unknown" and "-dirty" builds are not one
  static bool is_commit(const std::string& value);

  // for auto_check: is there something newer than this build, by the requests GitHub doesn't rate limit
  bool probe_for_update();

  // "location: https://github.com/6413/ecps_gui/releases/tag/v1.0.4" -> "1.0.4"
  static std::string tag_from_redirect(const std::string& headers);

  // the commit a branch is on, from the ref listing git clones read (github.com/<repo>.git/info/refs): not the API,
  // so not counted against its hourly limit. Each line is "<4 hex length><40 hex commit> refs/heads/<branch>"
  static std::string branch_commit(const std::string& repo, const std::string& branch);

  static std::string run_capture(const std::string& command, std::size_t limit = 1 << 16);

  // ecps_version = "0.97";
  static std::string parse_version(const std::string& body);

  static std::vector<int> numbers(const std::string& version);

  static bool is_newer(const std::string& candidate, const std::string& current);

  // the JSON string whose opening quote is at body[open], unescaped (\uXXXX to UTF-8)
  static std::string json_string_at(const std::string& body, std::size_t open);

  // from GitHub's release list: the notes of the releases newer than `from` and up to `to`, newest first. A line
  // already listed (a release made again with the same notes) is left out, and so are notes that say nothing ("Up")
  static std::vector<release_notes_t> parse_changes(const std::string& body, const std::string& from, const std::string& to);


  std::mutex mutex;
  std::vector<release_notes_t> upcoming_changes;
  std::vector<release_notes_t> brought_changes;
  std::string brought_from;
  std::string latest_version;
  std::string opened_program; // from_server: which one this is, as the server names it
  std::string error_text;
  std::string built_path;
  std::chrono::steady_clock::time_point last_poll;
  // the first look a few seconds after the start, so it doesn't slow it down
  std::chrono::steady_clock::time_point next_auto_check = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  // the last full check() that a look started: it reads the rate limited API
  std::chrono::steady_clock::time_point last_full_check{};
  std::atomic<bool> auto_check_running{false};
  // what the last probe found (auto_check's thread only)
  std::string probe_ecps_commit;
  std::string probe_fan_commit;
bool last_probe_failed = false;
  std::chrono::steady_clock::time_point restart_at;
  bool notice_loaded = false;
  std::string notice_text;
  std::chrono::steady_clock::time_point notice_until;
};
