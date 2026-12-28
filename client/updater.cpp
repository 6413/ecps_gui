// The updater (updater.h): looking for a release, taking it in place and starting it again
#include "gui_std.h" // precompiled, first
#include "ecps_system.h"
#include "ecps_core.h"

// ---- updater.h

std::string updater_t::latest() {
    std::lock_guard<std::mutex> lock(mutex);
    return latest_version;
  }

std::string updater_t::error() {
    std::lock_guard<std::mutex> lock(mutex);
    return error_text;
  }

std::string updater_t::build_label() {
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

std::string updater_t::build_short() {
    std::string ecps = build_info("ecps");
    std::string fan = build_info("fan");
    if (!is_commit(ecps)) {
      return {};
    }
    return "ecps " + ecps.substr(0, 7) + (is_commit(fan) ? ", fan " + fan.substr(0, 7) : std::string());
  }

void updater_t::refocus_after_update(std::uintptr_t own_window) {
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

std::string updater_t::update_notice() {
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

void updater_t::check() {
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

void updater_t::start_update() {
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

void updater_t::auto_check() {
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

void updater_t::tick() {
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

int updater_t::seconds_to_restart() {
    std::lock_guard<std::mutex> lock(mutex);
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(restart_at - std::chrono::steady_clock::now()).count();
    return left > 0 ? (int)((left + 999) / 1000) : 0;
  }

float updater_t::restart_time_left() {
    std::lock_guard<std::mutex> lock(mutex);
    std::chrono::duration<float> left = restart_at - std::chrono::steady_clock::now();
    return std::clamp(left / std::chrono::duration<float>(restart_delay), 0.f, 1.f);
  }

bool updater_t::waits_for_focus() const {
#if defined(_WIN32)
    return false;
#else
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    return !(wayland && *wayland) && window_focused && !window_focused();
#endif
  }

void updater_t::tick_restart() {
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

void updater_t::restart() {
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
    window_pause = picture_pause = {};
    swap_began = std::chrono::steady_clock::now();
    if (swap.start(exe_path().wstring(), exe_path().parent_path().wstring())) {
      fan::print("update: the new version gets ready beside this one");
      return;
    }
    restart_at_once();
#endif
  }

std::string updater_t::size_text(std::uint64_t bytes) {
    char buffer[32];
    if (bytes < (1u << 20)) {
      std::snprintf(buffer, sizeof(buffer), "%.0f KB", bytes / 1024.0);
    }
    else {
      std::snprintf(buffer, sizeof(buffer), "%.1f MB", bytes / 1048576.0);
    }
    return buffer;
  }

std::string updater_t::download_size() {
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

std::string updater_t::progress() {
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

auto updater_t::upcoming() -> std::vector<release_notes_t> {
    std::lock_guard<std::mutex> lock(mutex);
    return upcoming_changes;
  }

auto updater_t::brought(std::string& from) -> std::vector<release_notes_t> {
    std::lock_guard<std::mutex> lock(mutex);
    from = brought_from;
    return brought_changes;
  }

void updater_t::load_changes() {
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

void updater_t::nix_reset_progress() {
    nix_activities.clear();
    nix_read_at = 0;
    nix_partial_line.clear();
    nix_compile_percent = -1;
    std::lock_guard<std::mutex> lock(nix_mutex);
    nix_progress_text.clear();
  }

void updater_t::nix_read_progress() {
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

std::string updater_t::build_info_path() {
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

std::string updater_t::build_info(const std::string& key) {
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

bool updater_t::is_commit(const std::string& value) {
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

bool updater_t::probe_for_update() {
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

std::string updater_t::tag_from_redirect(const std::string& headers) {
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

std::string updater_t::branch_commit(const std::string& repo, const std::string& branch) {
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

std::string updater_t::run_capture(const std::string& command, std::size_t limit) {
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

std::string updater_t::parse_version(const std::string& body) {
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

std::vector<int> updater_t::numbers(const std::string& version) {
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

bool updater_t::is_newer(const std::string& candidate, const std::string& current) {
    auto a = numbers(candidate);
    auto b = numbers(current);
    std::size_t length = (std::max)(a.size(), b.size());
    a.resize(length);
    b.resize(length);
    return a > b;
  }

std::string updater_t::json_string_at(const std::string& body, std::size_t open) {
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

auto updater_t::parse_changes(const std::string& body, const std::string& from, const std::string& to) -> std::vector<release_notes_t> {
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