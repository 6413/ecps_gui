#pragma once

// "Check for updates" and, on Linux, "Update".
//  - the check only runs when the button is pressed. A Nix build knows the ecps_gui and fan commits it was
//    made from (ECPS_BUILD_INFO) and asks GitHub for the newest commit of each, so any push to either one
//    is an update. Without that (Windows, a dev build) it downloads client/version.h from the main branch
//    and compares the number. Nothing is sent but those requests
//  - updating (Linux, the Nix package) can't replace the binary, it is in the read-only store. Instead
//    `nix build` of the flake runs in the background, and when it finishes the client re-executes the new
//    build, with the newest fan, by itself a second or so after it finishes, no reopening. The result is linked as
//    ecps_update_result next to the settings, which keeps the build from being garbage collected.
//    Progress is written to ecps_update.log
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
  // Windows, the new version takes over while this one is still open (update_swap.h): the settings that are only written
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

  std::string latest() {
    std::lock_guard<std::mutex> lock(mutex);
    return latest_version;
  }

  std::string error() {
    std::lock_guard<std::mutex> lock(mutex);
    return error_text;
  }

  // what this build is, and so what an update check compares: commits from a Nix build, else the number
  std::string build_label() {
    if (from_server) {
      return fan::tr("The server you opened this from keeps it up to date");
    }
    std::string ecps = build_info("ecps");
    std::string fan = build_info("fan");
    if (!windows && is_commit(ecps)) {
      return "ecps " + ecps.substr(0, 7) + (is_commit(fan) ? ", fan " + fan.substr(0, 7) : std::string());
    }
    if (!windows) {
      // says what was actually found, so the reason is on screen
      if (build_info_path().empty()) {
        return "no build-info file, so this build isn't from the current Nix package. Version check only";
      }
      return "build-info says ecps=" + (ecps.empty() ? std::string("(missing)") : ecps.substr(0, 24)) + ", not a commit. Version check only";
    }
    return "version numbers";
  }

  // "ecps 74e2526, fan 54624b9" of this build, empty when it doesn't know its commits
  std::string build_short() {
    std::string ecps = build_info("ecps");
    std::string fan = build_info("fan");
    if (!is_commit(ecps)) {
      return {};
    }
    return "ecps " + ecps.substr(0, 7) + (is_commit(fan) ? ", fan " + fan.substr(0, 7) : std::string());
  }

  // after an update restart: the window that was in front before it (a game), and until when it is given back
  std::uintptr_t refocus_window = 0;
  std::chrono::steady_clock::time_point refocus_until;
  // when this version started after an update restart (zero otherwise)
  std::chrono::steady_clock::time_point restarted_at;
  // Linux: whether the window has the focus, and minimizing it. Wayland gives a new window the focus and a program
  // can't refuse it, so after an update it is minimized when it didn't have the focus before (a game did)
  std::function<bool()> window_focused;
  std::function<void()> minimize_window;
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
  void refocus_after_update(std::uintptr_t own_window) {
#if defined(_WIN32)
    own_hwnd = own_window;
    update_notice(); // reads the marker the old version left
    // Put in front again as it was. Raised once was not enough: the start (the focus going back to the game, the
    // window showing for real) stacked it below again. For the first 8 s, whenever a window covers it, it goes in
    // front again (at most every 200 ms). A mouse click means the user is arranging windows: it stops then
    // (under the old version's window it is in its place already: nothing to do before that one is gone)
    if (raise_after_restart && own_window && !(old_window && IsWindowVisible((HWND)old_window))) {
      HWND own = (HWND)own_window;
      auto now = std::chrono::steady_clock::now();
      auto since = now - restarted_at;
      bool clicked = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) || (GetAsyncKeyState(VK_RBUTTON) & 0x8000);
      if (since > std::chrono::seconds(8) || clicked || raises_done >= 40) {
        raise_after_restart = false;
        fan::print("update: stopped keeping the window in front (" +
          std::string(clicked ? "a mouse click" : raises_done >= 40 ? "raised 40 times" : "8 s passed") + ", raised " +
          std::to_string(raises_done) + " times)");
      }
      else if (IsWindowVisible(own) && !IsIconic(own) && now - raised_at > std::chrono::milliseconds(200)) {
        HWND cover = covering_window(own);
        if (cover || (raises_done == 0 && !old_window)) {
          raised_at = now;
          raise_without_focus(own);
          ++raises_done;
          if (raises_done == 1) {
            fan::print("update: the window was in front before the update, put in front again" + (cover ? " over " + describe_window(cover) : std::string()));
          }
          else if (cover && raises_done <= 6) {
            HWND still = covering_window(own);
            fan::print("update: " + describe_window(cover) + " went over the window, put in front again" +
              (still ? std::string(" (still under ") + describe_window(still) + ")" : std::string()));
          }
        }
      }
    }
    // The new window sometimes came up minimized after an update. In the first seconds it is put back, shown
    // without taking the focus (a game in front keeps it). Later the user may minimize it themselves
    if (restarted_at != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() < restarted_at + std::chrono::seconds(3)) {
      HWND own = (HWND)own_window;
      if (own && IsIconic(own)) {
        ShowWindow(own, SW_SHOWNOACTIVATE);
        fan::print("update: the window started minimized, shown again");
      }
    }
    if (!refocus_window || std::chrono::steady_clock::now() > refocus_until) {
      refocus_window = 0;
      return;
    }
    HWND front = GetForegroundWindow();
    if (front && (std::uintptr_t)front == own_window) {
      HWND game = (HWND)refocus_window;
      refocus_window = 0;
      if (IsWindow(game) && game != front && (std::uintptr_t)game != old_window) { // the old version had it: it is ours now
        SetForegroundWindow(game);
      }
    }
#else
    (void)own_window;
    update_notice(); // reads the marker the old version left
    // Wayland gives the new window the focus: minimized once in the first 3 s, so the compositor gives it back
    if (minimize_after_restart) {
      if (std::chrono::steady_clock::now() > restarted_at + std::chrono::seconds(10)) {
        minimize_after_restart = false;
        fan::print("update: the window did not take the focus in the first 10 s, left as it is");
      }
      else if (window_focused && window_focused() && minimize_window) {
        minimize_after_restart = false;
        minimize_window();
        fan::print("update: the window took the focus from what was in front, minimized to give it back");
      }
    }
#endif
  }

  // text for a few seconds after the program restarted itself into an update, empty otherwise
  std::string update_notice() {
    if (!notice_loaded) {
      notice_loaded = true;
      std::error_code ec;
#if defined(_WIN32)
      cleanup_windows();
#endif
      if (std::filesystem::exists(restarted_file, ec)) {
        std::ifstream in(restarted_file);
        std::string previous;
        std::getline(in, previous);
        // the window that was in front when the old version restarted (a game): it gets the focus back
        std::string front;
        std::getline(in, front);
        std::string was_in_front;
        std::getline(in, was_in_front);
        in.close();
#if defined(_WIN32)
        raise_after_restart = was_in_front == "1";
#else
        // empty from a version before this: left as it was
        minimize_after_restart = was_in_front == "0";
        fan::print(std::string("update: before the restart the window ") + (was_in_front == "1" ? "had the focus" :
          was_in_front == "0" ? "did not have the focus, minimized if it takes it now" : "did not say if it had the focus (older version)"));
#endif
        refocus_window = (std::uintptr_t)std::strtoull(front.c_str(), nullptr, 10);
        refocus_until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        restarted_at = std::chrono::steady_clock::now();
        std::filesystem::remove(restarted_file, ec);
        std::string now_running = build_short();
        notice_text = "Updated";
        if (!previous.empty()) {
          notice_text += " from " + previous;
        }
        notice_text += " to " + (now_running.empty() ? std::string("v") + ecps_version : now_running);
        notice_until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        // from a version number (not the commits of a Nix build): About lists what changed since it
        std::string from = previous.size() > 1 && (previous[0] == 'v' || previous[0] == 'V') ? previous.substr(1) : previous;
        if (!from.empty() && from.find_first_not_of("0123456789.") == std::string::npos && is_newer(ecps_version, from)) {
          std::lock_guard<std::mutex> lock(mutex);
          brought_from = from;
        }
      }
    }
    if (std::chrono::steady_clock::now() < notice_until) {
      return notice_text;
    }
    return {};
  }

  void check() {
    state_e current = state.load();
    if (current == state_e::checking || current == state_e::building) {
      return;
    }
    state = state_e::checking;
    std::thread([this] {
      if (from_server) {
        std::string there = fan::program_on_server();
        std::lock_guard<std::mutex> lock(mutex);
        if (there.empty()) {
          error_text = fan::tr("The server did not answer");
          state = state_e::failed;
          return;
        }
        if (opened_program.empty()) {
          opened_program = there;
        }
        latest_version = fan::tr("a new version is on the server");
        state = there != opened_program ? state_e::available : state_e::up_to_date;
        return;
      }
      // a Nix build knows the commits it was made from, then any push to ecps_gui or fan counts as an
      // update, no version bump needed. Anything else compares the number in version.h
      std::string built_ecps = build_info("ecps");
      std::string built_fan = build_info("fan");
      // a Nix package build has the file. One that doesn't know its commit (built from a local tree) can't say
      // whether it is behind, so it is offered the newest build: that one, made from GitHub, records its commit
      if (!windows && !build_info_path().empty()) {
        // from git's ref listing, not the API: the API allows 60 an hour and then says 403
        std::string latest_ecps = branch_commit("6413/ecps_gui", "main");
        std::string latest_fan = branch_commit("6413/fan", "master");
        std::lock_guard<std::mutex> lock(mutex);
        if (latest_ecps.empty()) {
          error_text = "could not read the latest commit, is curl installed and the network up?";
          state = state_e::failed;
          return;
        }
        if (!is_commit(built_ecps)) {
          latest_version = "ecps " + latest_ecps.substr(0, 7) + " (this build doesn't know its own commit)";
          state = state_e::available;
          return;
        }
        bool ecps_changed = latest_ecps != built_ecps;
        // a fan the build doesn't know (or GitHub didn't answer for) is not reported as a change
        bool fan_changed = is_commit(latest_fan) && is_commit(built_fan) && latest_fan != built_fan;
        latest_version.clear();
        if (ecps_changed) {
          latest_version += "ecps " + latest_ecps.substr(0, 7);
        }
        if (fan_changed) {
          latest_version += std::string(latest_version.empty() ? "" : ", ") + "fan " + latest_fan.substr(0, 7);
        }
        state = (ecps_changed || fan_changed) ? state_e::available : state_e::up_to_date;
        return;
      }
#if defined(_WIN32)
      if (windows) {
        std::string body = run_capture(std::string("curl -fsSL --max-time 15 \"") + releases_url + "\"", 8 << 20);
        std::string tag, url;
        std::uint64_t size = 0;
        bool found = parse_release(body, tag, url, size);
        std::lock_guard<std::mutex> lock(mutex);
        if (!found) {
          error_text = body.empty() ? "could not reach GitHub, is the network up?" : "no Windows download (.7z or .zip) in the newest GitHub release";
          state = state_e::failed;
          return;
        }
        latest_version = tag;
        asset_url = url;
        asset_size = size;
        // only what changed, when the release has a package from the version running now (update_package.h)
        patch_url.clear();
        patch_size = 0;
        std::uint64_t small_size = 0;
        if (find_update_package(body, ecps_version, tag, patch_url, small_size)) {
          patch_size = small_size;
        }
        upcoming_changes = parse_changes(body, ecps_version, tag);
        state = is_newer(tag, ecps_version) ? state_e::available : state_e::up_to_date;
        return;
      }
#endif
      std::string body = run_capture(std::string("curl -fsSL --max-time 10 ") + version_url);
      std::string found = parse_version(body);
      std::lock_guard<std::mutex> lock(mutex);
      if (found.empty()) {
        error_text = "could not read the latest version, is curl installed and the network up?";
        state = state_e::failed;
        return;
      }
      latest_version = found;
      state = is_newer(found, ecps_version) ? state_e::available : state_e::up_to_date;
    }).detach();
  }

  // Linux: build the new release in the background
  void start_update() {
    if (from_server && state.load() == state_e::available) {
      fan::open_program_again();
      return;
    }
    if (!self_updates() || state.load() != state_e::available) {
      return;
    }
    std::error_code ec;
    std::filesystem::remove(ready_file, ec);
    std::filesystem::remove(failed_file, ec);
#if !defined(_WIN32)
    // the log is of this update only: appended to forever, the error of the newest build was lost among old ones
    std::filesystem::remove(log_file, ec);
    std::filesystem::remove(nix_progress_file, ec);
    nix_reset_progress();
#endif
    state = state_e::building;
#if defined(_WIN32)
    phase = 1;
    downloaded = 0;
    std::thread([this] { install_windows(); }).detach();
#else
    // --override-input makes the build use the newest fan, not the commit flake.nix pins, so a push to
    // fan alone is enough. --refresh stops nix from answering with a copy it fetched earlier
    std::string command =
      "nohup sh -c 'out=$(nix --extra-experimental-features \"nix-command flakes\" build --refresh --out-link ecps_update_result "
      "--override-input fan github:6413/fan --log-format internal-json "
      "--print-out-paths \"" + std::string(flake_ref) + "\" 2>>" + nix_progress_file + ") "
      "&& printf \"%s\" \"$out\" > " + ready_file + " || : > " + failed_file + "' >/dev/null 2>&1 &";
    if (std::system(command.c_str()) != 0) {
      std::lock_guard<std::mutex> lock(mutex);
      error_text = "could not start nix";
      state = state_e::build_failed;
    }
#endif
  }

  // Looks for updates on its own: a few seconds after the start, then every 5 seconds. That uses requests GitHub doesn't
  // count against the 60 an hour its API allows without an account (the API is what check() reads); only when one
  // of them shows something new does the full check() run. A background look that fails changes nothing on screen
  void auto_check() {
    auto now = std::chrono::steady_clock::now();
    if (from_server) {
      // no curl, git or nix there: the server is asked, once right away for what this one is, then every minute
      state_e current = state.load();
      if (now < next_auto_check || auto_check_running.load() || (current != state_e::idle && current != state_e::up_to_date && current != state_e::failed)) {
        return;
      }
      next_auto_check = now + std::chrono::minutes(1);
      auto_check_running = true;
      std::thread([this] {
        std::string there = fan::program_on_server();
        {
          std::lock_guard<std::mutex> lock(mutex);
          if (!there.empty() && opened_program.empty()) {
            opened_program = there;
          }
          else if (!there.empty() && there != opened_program) {
            latest_version = fan::tr("a new version is on the server");
            state = state_e::available;
          }
        }
        auto_check_running = false;
      }).detach();
      return;
    }
    if (auto_check_running.load() || now < next_auto_check) {
      return;
    }
    next_auto_check = now + std::chrono::seconds(5);
    state_e current = state.load();
    // an update found, being installed or restarting into: nothing more to look for. After a failed build it keeps
    // looking, a fix pushed later is a new update (without this the icon never came back until a restart)
    if (current != state_e::idle && current != state_e::up_to_date && current != state_e::failed &&
      current != state_e::build_failed) {
      return;
    }
    auto_check_running = true;
    std::thread([this] {
    bool changed = probe_for_update();
    bool probe_failed = last_probe_failed;
    // A Nix build: the probe read the new commits already (git's ref listing, not rate limited), so the update is
    // offered from them. Going through check() asked GitHub's API, 60 requests an hour for everyone behind the same
    // address: once over, the check failed, nothing was offered and "Update automatically" never started a build
    if (changed && !windows && !build_info_path().empty() && is_commit(build_info("ecps"))) {
      std::string ecps = probe_ecps_commit;
      std::string fan = probe_fan_commit;
      std::string built_fan = build_info("fan");
      std::string found;
      if (is_commit(ecps) && ecps != build_info("ecps")) {
        found += "ecps " + ecps.substr(0, 7);
      }
      if (is_commit(fan) && is_commit(built_fan) && fan != built_fan) {
        found += std::string(found.empty() ? "" : ", ") + "fan " + fan.substr(0, 7);
      }
      std::lock_guard<std::mutex> lock(mutex);
      state_e now_state = state.load();
      // the commits whose build just failed are not offered again (that rebuilt them every 5 seconds), a newer push is
      bool failed_same = now_state == state_e::build_failed && found == latest_version;
      if (!found.empty() && !failed_same && (now_state == state_e::idle || now_state == state_e::up_to_date ||
        now_state == state_e::failed || now_state == state_e::build_failed)) {
        latest_version = found;
        state = state_e::available;
      }
      auto_check_running = false;
      return;
    }
    // if GitHub could not be read at all, still run the full check so the About panel says why. The full check reads
    // the API, 60 an hour: at most once a minute, also when the network is down and every look fails
    auto at = std::chrono::steady_clock::now();
    // an update already offered needs no new look, and after a failed one (GitHub says 403 once the 60 are used up)
    // the next waits 15 minutes: a look every minute kept the limit used up and every look failed
    state_e seen = state.load();
    auto wait = seen == state_e::failed ? std::chrono::minutes(15) : std::chrono::minutes(1);
    if ((changed || probe_failed) && seen != state_e::available && at - last_full_check >= wait) {
      last_full_check = at;
      check();
    }
    auto_check_running = false;
    }).detach();
  }

  // when the window's contents began to be made for this frame, for the log's slow frames after an update
  std::chrono::steady_clock::time_point contents_from{};

  // GUI thread, every frame: cheap, looks at the two files once a second while a build runs
  void tick() {
    contents_from = std::chrono::steady_clock::now();
    auto_check();
    if (windows || state.load() != state_e::building) {
      return;
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_poll < std::chrono::seconds(1)) {
      return;
    }
    last_poll = now;
    std::error_code ec;
    nix_read_progress();
    if (std::filesystem::exists(failed_file, ec)) {
      std::lock_guard<std::mutex> lock(mutex);
      error_text = std::string("nix build failed, see ") + log_file;
      state = state_e::build_failed;
    }
    else if (std::filesystem::exists(ready_file, ec)) {
      std::ifstream in(ready_file);
      std::string path;
      std::getline(in, path);
      while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' ')) {
        path.pop_back();
      }
      std::lock_guard<std::mutex> lock(mutex);
      if (path.empty() || !std::filesystem::exists(path + "/bin/ecps", ec)) {
        error_text = std::string("the build finished but its result is missing, see ") + log_file;
        state = state_e::build_failed;
      }
      else {
        built_path = path;
        restart_at = now + restart_delay;
        state = state_e::ready;
      }
    }
  }

  // the pause between a finished update and the restart into it: time for the toast's "Later". It was 8 s, the
  // biggest part of the time the window was away for an update
  static constexpr std::chrono::milliseconds restart_delay{3000};
  // "Later" on the update toast: no restart until Restart now (or the next start, which is the new build anyway)
  std::atomic<bool> held{false};
  bool told_waiting_focus = false;
  // seconds until the restart, 0 once due
  int seconds_to_restart() {
    std::lock_guard<std::mutex> lock(mutex);
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(restart_at - std::chrono::steady_clock::now()).count();
    return left > 0 ? (int)((left + 999) / 1000) : 0;
  }
  // how much of that time is left, 1 to 0
  float restart_time_left() {
    std::lock_guard<std::mutex> lock(mutex);
    std::chrono::duration<float> left = restart_at - std::chrono::steady_clock::now();
    return std::clamp(left / std::chrono::duration<float>(restart_delay), 0.f, 1.f);
  }

  // Linux X11: a new window takes the focus from what is in front, a game, so the restart waits for the window to be
  // in front again. Wayland compositors don't give a new window the focus unless asked to: there the countdown just
  // runs out (waiting there left it at 0 for as long as a game was played)
  bool waits_for_focus() const {
#if defined(_WIN32)
    return false;
#else
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    return !(wayland && *wayland) && window_focused && !window_focused();
#endif
  }

  // GUI thread, every frame: a finished build restarts the program into itself after a short pause
  void tick_restart() {
#if !defined(_WIN32)
    // the countdown keeps going meanwhile: run out, the restart comes as soon as the window is back in front
    if (state.load() == state_e::ready && waits_for_focus() && std::chrono::steady_clock::now() >= restart_at) {
      if (!told_waiting_focus) {
        told_waiting_focus = true;
        fan::print("update: ready, restarting once the window has the focus again (the new one would take it from what is in front)");
      }
      return;
    }
#endif
#if defined(_WIN32)
    if (swap.state() != update_swap_t::state_e::none) {
      tick_swap();
      return;
    }
#endif
    if (state.load() == state_e::ready && !held.load() && std::chrono::steady_clock::now() >= restart_at) {
      restart();
    }
  }

#if defined(_WIN32)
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
    marker << "v" << ecps_version << '\n';
    // an update restarts in the background, often during a game: the new version hands the focus back to it
    marker << (std::uintptr_t)GetForegroundWindow() << '\n';
    // in front on its monitor (other windows behind it, a game on another monitor): the new one comes up in front
    marker << (is_in_front_on_its_monitor((HWND)own_hwnd) ? "1" : "0") << '\n';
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
  // every frame while the new version gets ready beside this one
  void tick_swap() {
    auto now = swap.state();
    if (staying) {
      if (swap.is_shown() && !only_shares) {
        // both are there for a moment, so nothing is missing in between: the picture and the voice
        Sleep(120);
        only_shares = true;
        if (stop_sound) {
          stop_sound();
        }
        // the keyboard goes on to the new window, only this one may give it away
        if (GetForegroundWindow() == (HWND)own_hwnd) {
          if (HWND next = swap.other_window()) {
            SetForegroundWindow(next);
          }
        }
        ShowWindow((HWND)own_hwnd, SW_HIDE);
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
      stay_until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      fan::print("update: this one stays in the channel until the new one shows");
      swap.go(true);
      return;
    }
    if (leave_server) {
      leave_server();
    }
    swap.go();
    if (before_restart) {
      before_restart();
    }
    // this window keeps its last picture until then
    if (swap.wait_shown(std::chrono::seconds(4))) {
      Sleep(100); // until the new window is really on the screen, a few refreshes: no hole between the two
    }
    else if (swap.is_gone()) {
      fan::print("update: the new version ended before its window was there, started again");
      write_marker();
      start_new_version();
    }
    log_capture().restore();
    TerminateProcess(GetCurrentProcess(), 0);
  }
  void end_after_swap() {
    if (leave_server) {
      leave_server();
    }
    fan::print("update: the new version is there, this one ends");
    if (before_restart) {
      before_restart();
    }
    log_capture().restore();
    TerminateProcess(GetCurrentProcess(), 0);
  }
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
  // this one ends first, its window is gone until the new one has its own
  void restart_at_once() {
    write_marker();
    write_state();
    fan::print("update: starting the new version, this one closes");
    if (start_new_version()) {
      if (before_restart) {
        before_restart();
      }
      log_capture().restore();
      TerminateProcess(GetCurrentProcess(), 0);
    }
    std::error_code ec;
    std::filesystem::remove(restarted_file, ec);
    std::lock_guard<std::mutex> lock(mutex);
    error_text = "the update is installed, but the new version did not start. Start it by hand";
    state = state_e::build_failed;
  }
#endif

  // replaces this process with the new build. Only returns when that fails
  void restart() {
#if !defined(_WIN32)
    std::string binary;
    {
      std::lock_guard<std::mutex> lock(mutex);
      binary = built_path + "/bin/ecps";
    }
    {
      // what we were, for the "Updated from ... to ..." line the new process shows
      std::ofstream marker(restarted_file, std::ios::trunc);
      std::string was = build_short();
      marker << (was.empty() ? std::string("v") + ecps_version : was) << '\n';
      marker << '\n';
      bool focused = window_focused && window_focused();
      marker << (focused ? "1" : "0") << '\n';
      fan::print(std::string("update: restarting, the window ") + (focused ? "has" : "does not have") + " the focus");
    }
    // only here, so a normal close or a crash never brings the old session back
    if (collect_state) {
      std::string state = collect_state();
      if (!state.empty()) {
        std::ofstream out(state_file, std::ios::trunc);
        out << state;
      }
    }
    if (before_restart) {
      before_restart();
    }
    // the new process must not inherit our capture pipes, nobody would read them
    log_capture().restore();
    execl(binary.c_str(), binary.c_str(), (char*)nullptr);
    std::lock_guard<std::mutex> lock(mutex);
    error_text = "could not start the new version";
    state = state_e::build_failed;
#else
    if (swap.state() != update_swap_t::state_e::none) {
      return; // on its way
    }
    held = false;
    if (save_settings) {
      save_settings();
    }
    settings_were = settings_now();
    write_marker();
    if (swap.start(exe_path().wstring(), exe_path().parent_path().wstring())) {
      fan::print("update: the new version gets ready beside this one");
      return;
    }
    restart_at_once();
#endif
  }

  // "12.3 MB"
  static std::string size_text(std::uint64_t bytes) {
    char buffer[32];
    if (bytes < (1u << 20)) {
      std::snprintf(buffer, sizeof(buffer), "%.0f KB", bytes / 1024.0);
    }
    else {
      std::snprintf(buffer, sizeof(buffer), "%.1f MB", bytes / 1048576.0);
    }
    return buffer;
  }
  // how big the download of the update found is, empty when not known (the Nix one is known only once it runs)
  std::string download_size() {
#if defined(_WIN32)
    if (patch_size) {
      return size_text(patch_size);
    }
    if (asset_size) {
      return size_text(asset_size);
    }
#endif
    return {};
  }

  // "Downloading 12.3 / 45.6 MB (27%)", "Installing", on Nix also "Compiling 40%"; empty before it knows anything
  std::string progress() {
#if defined(_WIN32)
    if (phase == 1) {
      std::uint64_t total = download_total ? download_total.load() : asset_size.load();
      std::uint64_t done = downloaded;
      if (total) {
        return "Downloading " + size_text(done) + " / " + size_text(total) + " (" +
          std::to_string((std::min<std::uint64_t>)(done * 100 / total, 100)) + "%)";
      }
      return "Downloading " + size_text(done);
    }
    if (phase == 2) {
      return "Installing";
    }
    return {};
#else
    std::lock_guard<std::mutex> lock(nix_mutex);
    return nix_progress_text;
#endif
  }

  // what the update found brings, for the About panel
  std::vector<release_notes_t> upcoming() {
    std::lock_guard<std::mutex> lock(mutex);
    return upcoming_changes;
  }
  // after an update restart: what it brought and from which version, for the "Changes" dialog until it is closed
  std::vector<release_notes_t> brought(std::string& from) {
    std::lock_guard<std::mutex> lock(mutex);
    from = brought_from;
    return brought_changes;
  }
  // the About panel, when it opens: reads the releases' notes once. After an update restart the changes since the old
  // version, else the newest few up to this one
  void load_changes() {
    if (changes_requested.exchange(true)) {
      return;
    }
    std::thread([this] {
      std::string from;
      {
        std::lock_guard<std::mutex> lock(mutex);
        from = brought_from;
      }
      std::string body = run_capture(std::string("curl -fsSL --max-time 15 \"") + releases_url + "\"", 8 << 20);
      auto found = parse_changes(body, from.empty() ? std::string("0") : from, ecps_version);
      if (from.empty() && found.size() > 5) {
        found.resize(5);
      }
      std::lock_guard<std::mutex> lock(mutex);
      brought_changes = std::move(found);
      changes_loaded = true;
    }).detach();
  }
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

  void nix_reset_progress() {
    nix_activities.clear();
    nix_read_at = 0;
    nix_partial_line.clear();
    nix_compile_percent = -1;
    std::lock_guard<std::mutex> lock(nix_mutex);
    nix_progress_text.clear();
  }

  // the new lines of the JSON log: the activities' progress, and what a person would read appended to log_file
  void nix_read_progress() {
    std::ifstream in(nix_progress_file, std::ios::binary);
    if (!in) {
      return;
    }
    in.seekg(0, std::ios::end);
    std::uint64_t size = (std::uint64_t)in.tellg();
    if (size <= nix_read_at) {
      return;
    }
    in.seekg((std::streamoff)nix_read_at);
    std::string chunk((std::size_t)(size - nix_read_at), '\0');
    in.read(chunk.data(), (std::streamsize)chunk.size());
    nix_read_at = size;
    std::string text = nix_partial_line + chunk;
    std::size_t last_break = text.rfind('\n');
    if (last_break == std::string::npos) {
      nix_partial_line = text;
      return;
    }
    nix_partial_line = text.substr(last_break + 1);
    text.resize(last_break);

    std::string readable;
    std::size_t at = 0;
    while (at <= text.size()) {
      std::size_t end = text.find('\n', at);
      if (end == std::string::npos) {
        end = text.size();
      }
      std::string line = text.substr(at, end - at);
      at = end + 1;
      if (line.rfind("@nix ", 0) != 0) {
        // not nix's own (a plain message): kept as it is
        if (!line.empty()) {
          readable += line + "\n";
        }
        continue;
      }
      auto parsed = ecps_parse_json(line.substr(5));
      if (!parsed) {
        continue;
      }
      fan::json j = std::move(*parsed);
      if (!j.is_object()) {
        continue;
      }
      std::string action = j.value("action", std::string());
      int level = j.value("level", 0);
      if (action == "msg") {
        if (level <= 3) {
          readable += j.value("msg", std::string()) + "\n";
        }
      }
      else if (action == "start") {
        std::uint64_t id = j.value("id", (std::uint64_t)0);
        nix_activities[id].type = j.value("type", 0);
        std::string what = j.value("text", std::string());
        if (!what.empty() && level <= 3) {
          readable += what + "\n";
        }
      }
      else if (action == "result") {
        std::uint64_t id = j.value("id", (std::uint64_t)0);
        int type = j.value("type", 0);
        fan::json fields_copy = j.contains("fields") ? fan::json(j["fields"]) : fan::json();
        const fan::json* fields = fields_copy.is_array() ? &fields_copy : nullptr;
        // 105: progress [done, expected, running, failed]
        if (type == 105 && fields && fields->size() >= 2 && (*fields)[0].is_number() && (*fields)[1].is_number()) {
          auto& activity = nix_activities[id];
          activity.done = (*fields)[0].get<std::uint64_t>();
          activity.expected = (*fields)[1].get<std::uint64_t>();
        }
        // 101: a line the build printed. xmake's "[ 40%]: compiling ..." says how far the compile is
        else if ((type == 101 || type == 107) && fields && !fields->empty() && (*fields)[0].is_string()) {
          std::string out = (*fields)[0].get<std::string>();
          readable += "> " + out + "\n";
          std::size_t open = out.find('[');
          std::size_t percent = out.find("%]");
          if (open != std::string::npos && percent != std::string::npos && percent > open) {
            int value = 0;
            std::string text = out.substr(open + 1, percent - open - 1);
            auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error == std::errc{} && end == text.data() + text.size()) {
              nix_compile_percent = std::clamp(value, 0, 100);
            }
          }
        }
      }
    }
    if (!readable.empty()) {
      std::ofstream log(log_file, std::ios::binary | std::ios::app);
      log << readable;
    }

    // 101 a download, 103 copying store paths (a download from the cache, its size known at the start), 105 a build
    std::uint64_t copy_done = 0, copy_expected = 0, fetch_done = 0, fetch_expected = 0;
    bool building = false;
    for (const auto& [id, activity] : nix_activities) {
      if (activity.type == 103) {
        copy_done += activity.done;
        copy_expected += activity.expected;
      }
      else if (activity.type == 101) {
        fetch_done += activity.done;
        fetch_expected += std::max(activity.expected, activity.done);
      }
      else if (activity.type == 105) {
        building = true;
      }
    }
    std::uint64_t done = copy_expected ? copy_done : fetch_done;
    std::uint64_t expected = copy_expected ? copy_expected : fetch_expected;
    std::string progress;
    if (expected && done < expected) {
      progress = "Downloading " + size_text(done) + " / " + size_text(expected) + " (" +
        std::to_string(done * 100 / expected) + "%)";
    }
    else if (building) {
      progress = nix_compile_percent >= 0 ? "Compiling " + std::to_string(nix_compile_percent) + "%" : std::string("Compiling");
      if (expected) {
        progress += ", downloaded " + size_text(expected);
      }
    }
    else if (expected) {
      progress = "Downloaded " + size_text(expected);
    }
    std::lock_guard<std::mutex> lock(nix_mutex);
    nix_progress_text = progress;
  }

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
  static std::string build_info_path() {
    std::vector<std::filesystem::path> candidates;
    if (const char* env = std::getenv("ECPS_BUILD_INFO")) {
      candidates.push_back(env);
    }
  #if !defined(_WIN32)
    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) {
      candidates.push_back(exe.parent_path() / ".." / "share" / "ecps" / "build-info");
    }
  #endif
    candidates.push_back("build-info");
    for (const auto& path : candidates) {
      std::error_code exists_ec;
      if (std::filesystem::is_regular_file(path, exists_ec)) {
        return path.string();
      }
    }
    return {};
  }

  static std::string build_info(const std::string& key) {
    std::string path = build_info_path();
    if (path.empty()) {
      return {};
    }
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
      if (line.compare(0, key.size() + 1, key + "=") == 0) {
        std::string value = line.substr(key.size() + 1);
        while (!value.empty() && (value.back() == '\r' || value.back() == ' ')) {
          value.pop_back();
        }
        return value;
      }
    }
    return {};
  }

  // a full git commit id: 40 hex digits. "unknown" and "-dirty" builds are not one
  static bool is_commit(const std::string& value) {
    if (value.size() != 40) {
      return false;
    }
    for (char c : value) {
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
        return false;
      }
    }
    return true;
  }

  // for auto_check: is there something newer than this build, by the requests GitHub doesn't rate limit
  bool probe_for_update() {
    last_probe_failed = false;
#if defined(_WIN32)
    if (windows) {
      // github.com/<repo>/releases/latest redirects to .../releases/tag/v1.0.4: the headers say the newest version.
      // curl.exe without a console window (the popen in run_capture would flash one every minute)
      std::filesystem::path headers = std::filesystem::temp_directory_path() / "ecps_update_probe.txt";
      std::error_code ec;
      std::filesystem::remove(headers, ec);
      if (!run_hidden(system_tool(L"curl.exe"), L"-sI --max-time 10 -o \"" + headers.wstring() +
        L"\" https://github.com/6413/ecps_gui/releases/latest")) {
        return false;
      }
      std::ifstream in(headers, std::ios::binary);
      std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      in.close();
      std::filesystem::remove(headers, ec);
      std::string tag = tag_from_redirect(text);
      return !tag.empty() && is_newer(tag, ecps_version);
    }
#endif
    if (!build_info_path().empty()) {
      // a Nix build: a new commit on ecps_gui's main or fan's master, from git's own ref listing
      std::string built_ecps = build_info("ecps");
      std::string built_fan = build_info("fan");
      // a build that doesn't know its commit (a local or nixpkgs-style build, build-info says unknown) compares the
      // version number below instead, else it never saw an update
      if (is_commit(built_ecps)) {
    std::string ecps = branch_commit("6413/ecps_gui", "main");
    std::string fan = branch_commit("6413/fan", "master");
    probe_ecps_commit = ecps;
    probe_fan_commit = fan;
    last_probe_failed = ecps.empty() && fan.empty();
    return (is_commit(ecps) && ecps != built_ecps) || (is_commit(fan) && is_commit(built_fan) && fan != built_fan);
      }
    }
    // anything else compares version.h, read from GitHub's file host
    std::string found = parse_version(run_capture(std::string("curl -fsSL --max-time 10 ") + version_url));
    return !found.empty() && is_newer(found, ecps_version);
  }

  // "location: https://github.com/6413/ecps_gui/releases/tag/v1.0.4" -> "1.0.4"
  static std::string tag_from_redirect(const std::string& headers) {
    std::string lower = headers;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    std::size_t at = lower.find("\nlocation:");
    if (at == std::string::npos) {
      return {};
    }
    std::size_t end = headers.find_first_of("\r\n", at + 1);
    std::string location = headers.substr(at + 10, end == std::string::npos ? std::string::npos : end - at - 10);
    std::size_t tag = location.rfind("/tag/");
    if (tag == std::string::npos) {
      return {};
    }
    std::string value = location.substr(tag + 5);
    while (!value.empty() && (value.back() == ' ' || value.back() == '/')) {
      value.pop_back();
    }
    if (!value.empty() && (value[0] == 'v' || value[0] == 'V')) {
      value.erase(0, 1);
    }
    return value;
  }

  // the commit a branch is on, from the ref listing git clones read (github.com/<repo>.git/info/refs): not the API,
  // so not counted against its hourly limit. Each line is "<4 hex length><40 hex commit> refs/heads/<branch>"
  static std::string branch_commit(const std::string& repo, const std::string& branch) {
    std::string body = run_capture("curl -fsSL --max-time 10 \"https://github.com/" + repo +
      ".git/info/refs?service=git-upload-pack\"", 1 << 20);
    std::string ref = " refs/heads/" + branch;
    for (std::size_t at = body.find(ref); at != std::string::npos; at = body.find(ref, at + 1)) {
      std::size_t after = at + ref.size();
      bool whole = after == body.size() || body[after] == '\n' || body[after] == '\0';
      if (whole && at >= 40) {
        std::string commit = body.substr(at - 40, 40);
        if (is_commit(commit)) {
          return commit;
        }
      }
    }
    return {};
  }

  static std::string run_capture(const std::string& command, std::size_t limit = 1 << 16) {
    std::string output;
#if defined(_WIN32)
    // Not _popen: it starts cmd.exe, and the windowed build has no console of its own, so every check opened a console
    // window for a moment that took the focus. curl.exe runs directly with no window, its output through a pipe
    std::string arguments = command.rfind("curl ", 0) == 0 ? command.substr(5) : command;
    int wide_length = MultiByteToWideChar(CP_UTF8, 0, arguments.c_str(), (int)arguments.size(), nullptr, 0);
    std::wstring wide_arguments(wide_length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, arguments.c_str(), (int)arguments.size(), wide_arguments.data(), wide_length);
    std::wstring line = L"\"" + system_tool(L"curl.exe") + L"\" " + wide_arguments;
    SECURITY_ATTRIBUTES security {sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &security, 0)) {
      return output;
    }
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_end;
    PROCESS_INFORMATION pi {};
    BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(write_end);
    if (started) {
      char buffer[512];
      DWORD n = 0;
      while (ReadFile(read_end, buffer, sizeof(buffer), &n, nullptr) && n > 0 && output.size() < limit) {
        output.append(buffer, n);
      }
      WaitForSingleObject(pi.hProcess, 5000);
      CloseHandle(pi.hProcess);
      CloseHandle(pi.hThread);
    }
    CloseHandle(read_end);
    return output;
#else
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) {
      return output;
    }
    char buffer[512];
    std::size_t n;
    while ((n = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0 && output.size() < limit) {
      output.append(buffer, n);
    }
    pclose(pipe);
    return output;
#endif
  }

  // ecps_version = "0.97";
  static std::string parse_version(const std::string& body) {
    std::size_t at = body.find("ecps_version");
    if (at == std::string::npos) {
      return {};
    }
    std::size_t open = body.find('"', at);
    if (open == std::string::npos) {
      return {};
    }
    std::size_t close = body.find('"', open + 1);
    if (close == std::string::npos || close - open > 32) {
      return {};
    }
    std::string value = body.substr(open + 1, close - open - 1);
    for (char c : value) {
      if (!((c >= '0' && c <= '9') || c == '.')) {
        return {};
      }
    }
    return value;
  }

  static std::vector<int> numbers(const std::string& version) {
    std::vector<int> parts;
    std::size_t start = 0;
    while (start <= version.size()) {
      std::size_t dot = version.find('.', start);
      std::string piece = version.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
      parts.push_back(piece.empty() ? 0 : std::atoi(piece.c_str()));
      if (dot == std::string::npos) {
        break;
      }
      start = dot + 1;
    }
    return parts;
  }

  static bool is_newer(const std::string& candidate, const std::string& current) {
    auto a = numbers(candidate);
    auto b = numbers(current);
    std::size_t length = (std::max)(a.size(), b.size());
    a.resize(length);
    b.resize(length);
    return a > b;
  }

  // the JSON string whose opening quote is at body[open], unescaped (\uXXXX to UTF-8)
  static std::string json_string_at(const std::string& body, std::size_t open) {
    std::string out;
    auto append_utf8 = [&out](unsigned code) {
      if (code < 0x80) {
        out += (char)code;
      }
      else if (code < 0x800) {
        out += (char)(0xC0 | (code >> 6));
        out += (char)(0x80 | (code & 0x3F));
      }
      else if (code < 0x10000) {
        out += (char)(0xE0 | (code >> 12));
        out += (char)(0x80 | ((code >> 6) & 0x3F));
        out += (char)(0x80 | (code & 0x3F));
      }
      else {
        out += (char)(0xF0 | (code >> 18));
        out += (char)(0x80 | ((code >> 12) & 0x3F));
        out += (char)(0x80 | ((code >> 6) & 0x3F));
        out += (char)(0x80 | (code & 0x3F));
      }
    };
    for (std::size_t i = open + 1; i < body.size(); ++i) {
      char c = body[i];
      if (c == '"') {
        break;
      }
      if (c != '\\' || i + 1 >= body.size()) {
        out += c;
        continue;
      }
      char e = body[++i];
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += ' '; break;
        case 'r': case 'b': case 'f': break;
        case 'u': {
          if (i + 4 >= body.size()) {
            return out;
          }
          unsigned code = (unsigned)std::strtoul(body.substr(i + 1, 4).c_str(), nullptr, 16);
          i += 4;
          // an emoji comes as two of them
          if (code >= 0xD800 && code <= 0xDBFF && i + 6 < body.size() && body[i + 1] == '\\' && body[i + 2] == 'u') {
            unsigned low = (unsigned)std::strtoul(body.substr(i + 3, 4).c_str(), nullptr, 16);
            if (low >= 0xDC00 && low <= 0xDFFF) {
              code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
              i += 6;
            }
          }
          append_utf8(code);
          break;
        }
        default: out += e; break;   // \" \\ \/
      }
    }
    return out;
  }

  // from GitHub's release list: the notes of the releases newer than `from` and up to `to`, newest first. A line
  // already listed (a release made again with the same notes) is left out, and so are notes that say nothing ("Up")
  static std::vector<release_notes_t> parse_changes(const std::string& body, const std::string& from, const std::string& to) {
    std::vector<release_notes_t> result;
    std::vector<std::string> seen;
    for (std::size_t at = body.find("\"tag_name\""); at != std::string::npos;) {
      std::size_t next = body.find("\"tag_name\"", at + 10);
      std::size_t colon = body.find(':', at + 10);
      std::size_t open = colon == std::string::npos ? colon : body.find('"', colon + 1);
      if (open == std::string::npos) {
        break;
      }
      std::string tag = json_string_at(body, open);
      if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) {
        tag.erase(0, 1);
      }
      std::size_t key = body.find("\"body\"", at);
      if (!tag.empty() && is_newer(tag, from) && !is_newer(tag, to) && key != std::string::npos && key < next) {
        std::size_t value = body.find_first_not_of(" \t\r\n", body.find(':', key + 6) + 1);
        if (value != std::string::npos && body[value] == '"') {
          std::string text = json_string_at(body, value);
          release_notes_t notes{"v" + tag, {}};
          std::size_t start = 0;
          while (start <= text.size()) {
            std::size_t end = text.find('\n', start);
            std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
            start = end == std::string::npos ? text.size() + 1 : end + 1;
            std::size_t first = line.find_first_not_of(" \t-*");
            if (first == std::string::npos) {
              continue;
            }
            line = line.substr(first);
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
              line.pop_back();
            }
            std::string lower = line;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (lower == "up" || std::find(seen.begin(), seen.end(), line) != seen.end()) {
              continue;
            }
            seen.push_back(line);
            notes.lines.push_back(line);
          }
          if (!notes.lines.empty()) {
            result.push_back(std::move(notes));
          }
        }
      }
      at = next;
    }
    return result;
  }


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
