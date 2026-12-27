// Shared application state implementation.
#include "gui_std.h" // precompiled, first
#define ECPS_CORE_ONLY
#include "app_state.h"
#if defined(__linux__)
  #include <csignal>
  #include <unistd.h>
#endif


 fan::graphics::gui::settings_menu_t* fan_settings_menu() {
  return gloco() ? static_cast<fan::graphics::gui::settings_menu_t*>(gloco()->get_settings_menu()) : nullptr;
}


 std::vector<std::string> find_gpu_encoders(const std::vector<std::string>& compiled) {
  std::vector<std::string> usable;
  auto has = [&](const char* name) { return std::find(compiled.begin(), compiled.end(), name) != compiled.end(); };
#if defined(_WIN32)
  auto loads = [](const wchar_t* dll) {
    HMODULE module = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module) {
      FreeLibrary(module);
    }
    return module != nullptr;
  };
  if (has("h264_nvenc") && loads(L"nvEncodeAPI64.dll")) {
    usable.push_back("NVIDIA (h264_nvenc)");
  }
  if (has("h264_amf") && loads(L"amfrt64.dll")) {
    usable.push_back("AMD (h264_amf)");
  }
#else
  auto loads = [](const char* library) {
    void* handle = dlopen(library, RTLD_LAZY | RTLD_LOCAL);
    if (handle) {
      dlclose(handle);
    }
    return handle != nullptr;
  };
  if (has("h264_nvenc") && loads("libnvidia-encode.so.1")) {
    usable.push_back("NVIDIA (h264_nvenc)");
  }
  std::error_code error;
  if (has("h264_vaapi") && std::filesystem::exists("/dev/dri/renderD128", error)) {
    usable.push_back("VAAPI (h264_vaapi)");
  }
#endif
  return usable;
}


bool decode_queue_t::push(std::vector<uint8_t> frame, bool own, std::uint64_t due, std::uint64_t came) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      auto& queue = own ? own_frames : frames;
      if (queue.size() >= max_size) {
        queue.clear();
        if (!own) {
          frames_due.clear();
          frames_came.clear();
        }
        return false;
      }
      queue.push_back(std::move(frame));
      if (!own) {
        frames_due.push_back(due);
        frames_came.push_back(came ? came : precise_now_ns());
      }
    }
    cv.notify_one();
    return true;
  }


bool decode_queue_t::pop(std::vector<uint8_t>& frame, bool& own) {
    std::unique_lock<std::mutex> lock(mutex);
    auto give_up = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (true) {
      // the watched stream first when one is due, the corner preview may wait a frame
      std::uint64_t wait_ns = 0;
      if (!frames.empty()) {
        std::uint64_t due = frames_due.front(), now = precise_now_ns();
        // never more than 200 ms: a due time that far is a clock that changed, not a wait
        if (due <= now || due - now > 200'000'000ull || frames.size() >= pile_up) {
          own = false;
          popped_due = due;
          popped_came = frames_came.front();
          // marked here and not when queued: a trace starting with frames already waiting paired each put out with
          // the due time of a frame 100 ms later
          frame_trace.mark(frame_trace_t::due, due);
          frame_trace.mark(frame_trace_t::decoding, now);
          frame = std::move(frames.front());
          frames.pop_front();
          frames_due.pop_front();
          frames_came.pop_front();
          return true;
        }
        wait_ns = due - now;
        // the last ms is spun: a timed wait on Windows wakes up to a ms or two late, the frame then came out late by
        // an uneven amount
        if (wait_ns < 1'500'000ull) {
          lock.unlock();
          while (precise_now_ns() < due) {
            std::this_thread::yield();
          }
          lock.lock();
          continue;
        }
        wait_ns -= 1'000'000ull;
      }
      if (!own_frames.empty()) {
        own = true;
        frame = std::move(own_frames.front());
        own_frames.pop_front();
        return true;
      }
      if (std::chrono::steady_clock::now() >= give_up) {
        return false;
      }
      std::size_t had = frames.size() + own_frames.size();
      auto until = wait_ns ? std::min(give_up, std::chrono::steady_clock::now() + std::chrono::nanoseconds(wait_ns)) : give_up;
      cv.wait_until(lock, until, [&] { return frames.size() + own_frames.size() != had; });
    }
  }


void latest_frame_t::publish(frame_t& frame, std::uint64_t came) {
    std::lock_guard<std::mutex> lock(mutex);
    auto now = std::chrono::steady_clock::now();
    auto gap = now - last_publish;
    last_publish = now;
    if (gap < std::chrono::milliseconds(200)) {
      interval = interval.count() ? std::chrono::duration_cast<std::chrono::nanoseconds>(interval * 0.9 + gap * 0.1) :
        std::chrono::duration_cast<std::chrono::nanoseconds>(gap);
    }
    if (count == slot_count) {
      // the oldest goes back to the caller to be reused, the new one takes its place as the newest
      std::swap(slots[head], frame);
      slots_came[head] = came;
      head = (head + 1) % slot_count;
      ++dropped;
      arrived.notify_one();
      return;
    }
    std::swap(slots[(head + count) % slot_count], frame);
    slots_came[(head + count) % slot_count] = came;
    ++count;
    arrived.notify_one();
  }


bool latest_frame_t::take(frame_t& frame, bool pace, std::uint64_t* came) {
    std::lock_guard<std::mutex> lock(mutex);
    {
      auto at = std::chrono::steady_clock::now();
      auto gap = at - last_draw;
      last_draw = at;
      if (gap < std::chrono::milliseconds(200)) {
        draw_interval = draw_interval.count() ?
          std::chrono::duration_cast<std::chrono::nanoseconds>(draw_interval * 0.95 + gap * 0.05) :
          std::chrono::duration_cast<std::chrono::nanoseconds>(gap);
      }
    }
    least_waiting = std::min(least_waiting, count);
    if (++window_draws >= backlog_window) {
      // three or more waited at every draw for a second: two frames of delay that never go away, one is skipped and
      // the one left over stays as the buffer
      if (least_waiting >= 3) {
        head = (head + 1) % slot_count;
        --count;
        ++dropped;
      }
      window_draws = 0;
      least_waiting = slot_count;
    }
    ++draws_since_take;
    auto now = std::chrono::steady_clock::now();
    // The window draws a whole number of times per frame (60 fps on 120 Hz: two draws a frame). A new frame is taken
    // only every that many draws, and as soon as one is there when a turn found none. Taken whenever one was there
    // (and not too soon), frames that came out right at a draw went to that draw or the next by a ms: some were shown
    // for one refresh and some for three, the steady stutter. Now a frame that just misses its draw is shown at the
    // next one and the frames after it wait in turn, one frame further back, the timing no longer decides
    if (pace && interval.count() && draw_interval.count()) {
      double per_frame = (double)interval.count() / (double)draw_interval.count();
      int draws = (int)(per_frame + 0.5);
      if (draws >= 2 && std::abs(per_frame - draws) < 0.15) {
        if (draws_since_take < draws || count == 0) {
          return false;
        }
        draws_since_take = 0;
        last_take = now;
        std::swap(slots[head], frame);
        if (came) {
          *came = slots_came[head];
        }
        head = (head + 1) % slot_count;
        --count;
        return true;
      }
    }
    if (count == 0) {
      return false;
    }
    if (pace && count == 1 && interval.count() && draw_interval.count() && draw_interval * 2 < interval &&
      now - last_take < interval * 0.7) {
      return false;
    }
    last_take = now;
    draws_since_take = 0;
    std::swap(slots[head], frame);
    if (came) {
      *came = slots_came[head];
    }
    head = (head + 1) % slot_count;
    --count;
    return true;
  }


void stage_time_t::add(std::uint64_t ns) {
    ms.store(ms.load(std::memory_order_relaxed) * 0.95f + (f32_t)ns / 1e6f * 0.05f, std::memory_order_relaxed);
  }


stage_scope_t::~stage_scope_t() {
    stage.add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  }


 void lower_thread_priority() {
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}


 void request_precise_timers() {
#if defined(_WIN32)
  timeBeginPeriod(1);
#if defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
  PROCESS_POWER_THROTTLING_STATE state {};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
#endif
#endif
}


 void stop_worker_threads() {
  app_stopping.store(true);
  // the encode thread may be waiting for a pick in the Linux share dialog
  cancel_capture_open();
  // a worker stuck in a driver call must not keep the program from closing
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (worker_threads_active.load() > 0 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}


// Ends the program. exit() destroys the globals first, on the thread that closed the window, while the network loop, the
// sound and the detached helper threads still use them. On Linux that can wait for good: glibc's destructor of a
// condition variable waits until nobody sleeps on it, and the sound devices are drained. The window belongs to none of
// them, so it stayed on the screen until it was forced to quit. Nothing is saved by those destructors (the settings are
// written when they change, the log at each line), and the system takes back the rest
void end_program() {
#if defined(__linux__)
  // should one of these wait for good (a share dialog, a driver), the system ends the program
  std::signal(SIGALRM, SIG_DFL);
  alarm(4);
#endif
  stop_worker_threads();
#if defined(__linux__)
  std::_Exit(0);
#else
  std::exit(0);
#endif
}


midi_host_t::~midi_host_t() {
    stop();
  }


void midi_host_t::play(std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
    if (!start()) {
      return;
    }
    synth.midi(status, data1, data2);
  }


void midi_host_t::silence() {
    if (running.load()) {
      synth.all_notes_off();
    }
  }


bool midi_host_t::start() {
    if (running.load()) {
      return true;
    }
    if (failed) {
      return false;
    }
    player.target_frames = block_frames * 2;
    player.max_frames = block_frames * 12;
    if (!player.start()) {
      failed = true;
      fan::print("midi: no audio output to play the viewer's notes on");
      return false;
    }
    running = true;
    // the steinway recordings take a few seconds to decode, until then notes use the plain tone
    loader = std::thread([this] {
      auto directory = fan::audio::midi_sac_bank_t::find_directory();
    #if defined(_WIN32)
      if (directory.empty()) {
        fan::print("midi: downloading the piano recordings, the plain tone plays until they are here");
        if (fan::audio::midi_sac_bank_t::download()) {
          directory = fan::audio::midi_sac_bank_t::find_directory();
        }
        else {
          fan::print("midi: could not download the piano recordings (ecps_piano.7z from the GitHub release)");
        }
      }
    #endif
      if (directory.empty()) {
        fan::print("midi: audio/steinway keys not found (set ECPS_PIANO_DIR), using the built-in tone");
        return;
      }
      std::size_t loaded = fan::audio::midi_sac_bank_t::load_all(directory, synth);
      fan::print("midi: loaded", loaded, "steinway keys");
    });
    pump = std::thread([this] {
      std::array<f32_t, block_frames * fan::audio::stream_channels> block;
      while (running.load()) {
        bool sounding = synth.active_voices() != 0;
        if (sounding || player.get_buffered_frames() != 0) {
          while (running.load() && player.get_buffered_frames() < block_frames * 3) {
            block.fill(0.f);
            synth.render(block.data(), block_frames);
            player.push(block.data(), block_frames);
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    });
    return true;
  }


void midi_host_t::stop() {
    if (!running.exchange(false)) {
      return;
    }
    if (pump.joinable()) {
      pump.join();
    }
    if (loader.joinable()) {
      loader.join();
    }
    player.stop();
  }


void send_debug_t::raise(std::atomic<std::uint64_t>& value, std::uint64_t to) {
    std::uint64_t now = value.load(std::memory_order_relaxed);
    while (to > now && !value.compare_exchange_weak(now, to, std::memory_order_relaxed)) {}
  }


decode_queue_t decode_queue;
std::atomic<render_thread_t*> render_thread_ptr{nullptr};
std::atomic<bool> render_thread_ready{false};
std::atomic<bool> app_stopping{false};
std::atomic<int> worker_threads_active{0};
stage_times_t stage_times;
draw_rate_t draw_rate;
fan::window::input_injector_t host_input;
audio_share_t audio_share;
voice_chat_t voice_chat;
midi_host_t midi_host;
remote_logs_t remote_logs;
updater_t updater;
send_debug_t send_debug;
frame_pacing_t pacing_encoded, pacing_sent, pacing_arrived, pacing_shown;
display_phase_t display_phase;
frame_trace_t frame_trace;

void frame_trace_t::write() {
  static const char* names[stage_count] = {
    "made by the sharer", "arrived", "due", "decode started", "put out for drawing", "taken by the window", "window draws" };
  fan::print("trace: 2 s of watched frames, the ms between one and the next at each step (" +
    std::to_string(times[arrived].size()) + " frames)");
  for (int i = 0; i < stage_count; ++i) {
    std::string line = std::string("trace: ") + names[i] + ":";
    auto& s = times[i];
    for (std::size_t k = 1; k < s.size(); ++k) {
      char buffer[16];
      std::snprintf(buffer, sizeof(buffer), " %.1f", (double)(std::int64_t)(s[k] - s[k - 1]) / 1e6);
      line += buffer;
    }
    fan::print(line);
  }
  // how late each frame came out after its time (same frames in the same order)
  std::string line = "trace: put out after its time:";
  for (std::size_t k = 0; k < times[due].size() && k < times[published].size(); ++k) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), " %.1f", (double)(std::int64_t)(times[published][k] - times[due][k]) / 1e6);
    line += buffer;
  }
  fan::print(line);
}



std::string frame_pacing_t::take() {
  std::uint64_t n = count.exchange(0), sum = sum_us.exchange(0), sq = sum_sq.exchange(0), longest = max_us.exchange(0),
    late = uneven.exchange(0);
  if (!n) {
    return "no frames";
  }
  double mean = (double)sum / n, spread = std::sqrt(std::max(0.0, (double)sq / n - mean * mean));
  return fan::number_text(mean / 1000, 1) + " ms apart +-" + fan::number_text(spread / 1000, 1) + " (longest " +
    fan::number_text(longest / 1000.0, 0) + " ms, " + fan::number_text(100.0 * late / n, 1) + "% late)";
}

render_thread_t* get_render_thread() {
  return render_thread_ptr.load(std::memory_order_acquire);
}
