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
        most_waiting.store(std::max(most_waiting.load(std::memory_order_relaxed), (int)frames.size()), std::memory_order_relaxed);
      }
    }
    cv.notify_one();
    return true;
  }


bool decode_queue_t::more_due() {
    std::lock_guard<std::mutex> lock(mutex);
    return !frames.empty() && frames_due.front() <= precise_now_ns();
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


bool latest_frame_t::take(frame_t& frame, bool pace, std::uint64_t* came, bool newest) {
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
    if (newest && count > 1) {
      head = (head + count - 1) % slot_count;
      dropped += count - 1;
      count = 1;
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
fan::window::virtual_gamepad_t host_gamepad;
std::atomic<bool> host_gamepad_missing {false};
std::atomic<std::uint64_t> host_played_at {0};
audio_share_t audio_share;
voice_chat_t voice_chat;
midi_host_t midi_host;
remote_logs_t remote_logs;
delay_meter_t delay_meter;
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

// ---- notify_sounds_shared.h

std::vector<float> ecps_notify_sound::render(std::initializer_list<note_t> notes, float volume) {
  constexpr float attack = 0.025f;  // a soft swell, not a tap
  constexpr float fade = 0.2f;      // time constant of the fade out
  constexpr float length = 0.8f;    // each note, by then it's quiet
  constexpr float sample_rate = 48000.f;
  float end = 0.f;
  for (auto& note : notes) {
    end = std::max(end, note.start + length);
  }
  std::size_t frames = (std::size_t)(end * sample_rate);
  std::vector<float> pcm(frames * 2, 0.f);
  for (auto& note : notes) {
    std::size_t first = (std::size_t)(note.start * sample_rate);
    for (std::size_t i = first; i < frames; ++i) {
      float t = (float)(i - first) / sample_rate;
      if (t > length) {
        break;
      }
      float envelope = std::min(t / attack, 1.f) * std::exp(-t / fade);
      // the last 20 ms go to zero, no click at the end
      envelope *= std::min((length - t) / 0.02f, 1.f);
      float phase = 2.f * 3.14159265f * note.frequency * t;
      float s = (std::sin(phase) + 0.04f * std::sin(2.f * phase)) * envelope * note.loudness;
      pcm[i * 2] += s;
      pcm[i * 2 + 1] += s;
    }
  }
  float peak = 0.f;
  for (float s : pcm) {
    peak = std::max(peak, std::abs(s));
  }
  float scale = peak > 0.f ? 0.1f * std::min(volume, 2.f) / peak : 0.f;
  for (float& s : pcm) {
    s *= scale;
  }
  return pcm;
}

std::vector<float> ecps_notify_sound::pcm(kind_e kind, float volume) {
  switch (kind) {
    // low and calm notes. G4 then C5, quieter than the others: it's the one heard most
    case message: return render({{392.f, 0.f, 0.15f}, {523.25f, 0.11f, 0.13f}}, volume);
    // D4 up to A4 for a join, down for a leave: like the stream sounds, a little higher
    case join: return render({{293.66f, 0.f, 0.2f}, {440.f, 0.16f, 0.17f}}, volume);
    case leave: return render({{440.f, 0.f, 0.17f}, {293.66f, 0.16f, 0.2f}}, volume);
    // A3 up to E4 when a stream starts, down when it stops
    case stream_start: return render({{220.f, 0.f, 0.2f}, {329.63f, 0.16f, 0.17f}}, volume);
    case stream_stop: return render({{329.63f, 0.f, 0.17f}, {220.f, 0.16f, 0.2f}}, volume);
    // connection lost: E4 C4 A3 slowly down
    case disconnect: return render({{329.63f, 0.f, 0.17f}, {261.63f, 0.18f, 0.18f}, {220.f, 0.36f, 0.2f}}, volume);
    // something waits for you: the same note twice, E4
    case notification: return render({{329.63f, 0.f, 0.18f}, {329.63f, 0.22f, 0.16f}}, volume);
    default: return {};
  }
}

// ---- notify_sounds.h

void notify_sounds_t::request(kind_e kind) {
    if (kind == join || kind == leave || kind == stream_start || kind == stream_stop) {
      bool quiet = std::chrono::steady_clock::now().time_since_epoch().count() < people_quiet_until.load(std::memory_order_relaxed);
      const char* name = kind == join ? "someone came" : kind == leave ? "someone left" : kind == stream_start ? "a stream started" : "a stream stopped";
      fan::print(std::string("sound: ") + name + (quiet ? ", kept quiet: connected a moment ago" : ""));
      if (quiet) {
        return;
      }
    }
    pending.fetch_or(1u << kind, std::memory_order_relaxed);
  }

void notify_sounds_t::tick(f32_t volume) {
    std::uint32_t wanted = pending.exchange(0, std::memory_order_relaxed);
    if (!wanted || volume <= 0.f) {
      return;
    }
    if (volume != built_volume) {
      build(volume);
    }
    auto now = std::chrono::steady_clock::now();
    // the sounds wanted now are mixed into one clip: one audio output for all of them, not one each
    mixed.clear();
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      if (!(wanted & (1u << k)) || now - last_played[k] < std::chrono::milliseconds(400)) {
        continue;
      }
      last_played[k] = now;
      if (mixed.size() < pcm[k].size()) {
        mixed.resize(pcm[k].size(), 0.f);
      }
      for (std::size_t i = 0; i < pcm[k].size(); ++i) {
        mixed[i] += pcm[k][i];
      }
    }
    if (mixed.empty() || !started) {
      return;
    }
    for (f32_t& sample : mixed) {
      sample = std::clamp(sample, -1.f, 1.f);
    }
    (void)ecps_expected_sync([&] {
      // one push plays the clip once, then the player falls silent
      player.push(mixed.data(), (std::uint32_t)(mixed.size() / 2));
    });
  }

void notify_sounds_t::build(f32_t volume) {
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      pcm[k] = ecps_notify_sound::pcm((ecps_notify_sound::kind_e)k, volume);
    }
    if (!started) {
      started = player.start();
    }
    player.set_volume(1.f); // the requested volume is baked into the samples already
    built_volume = volume;
  }

// ---- core_state.h

bool latest_frame_t::wait(std::chrono::steady_clock::time_point until) {
    std::unique_lock<std::mutex> lock(mutex);
    return arrived.wait_until(lock, until, [this] { return count > 0; });
  }

void audio_share_t::leveler_t::reset() {
      level = 0.f;
      gain = 1.f;
    }

void audio_share_t::leveler_t::apply(f32_t* pcm, std::int32_t frames) {
      constexpr f32_t silence = 0.003f;  // about -50 dB: below it the level is left as it was
      constexpr f32_t target = 0.09f;    // about -21 dB, the level voices are normalized to
      constexpr f32_t min_gain = 0.5f;
      constexpr f32_t max_gain = 6.f;    // +15 dB
      std::int32_t samples = frames * (std::int32_t)fan::audio::stream_channels;
      if (samples <= 0) {
        return;
      }
      f64_t sum = 0.0;
      for (std::int32_t i = 0; i < samples; ++i) {
        sum += (f64_t)pcm[i] * pcm[i];
      }
      f32_t rms = (f32_t)std::sqrt(sum / samples);
      f32_t from = gain;
      if (rms > silence) {
        // up fast when it gets louder, down slowly when it gets quieter (a quiet scene stays quiet for a while)
        level = level <= 0.f ? rms : level + (rms - level) * (rms > level ? 0.2f : 0.02f);
        f32_t wanted = std::clamp(target / level, min_gain, max_gain);
        gain += (wanted - gain) * (wanted < gain ? 0.25f : 0.025f);
      }
      // the gain moves smoothly over the packet, a step would click
      for (std::int32_t f = 0; f < frames; ++f) {
        f32_t g = from + (gain - from) * ((f32_t)(f + 1) / frames);
        for (std::uint32_t c = 0; c < fan::audio::stream_channels; ++c) {
          f32_t& s = pcm[f * fan::audio::stream_channels + c];
          s *= g;
          // a soft knee above 0.8 instead of a hard clip, so boosted peaks don't crackle
          f32_t a = std::abs(s);
          if (a > 0.8f) {
            f32_t over = a - 0.8f;
            s = std::copysign(0.8f + 0.2f * over / (over + 0.2f), s);
          }
        }
      }
    }

f32_t voice_chat_t::speaker_t::normalize(f32_t* pcm, std::int32_t samples) {
      constexpr f32_t gate = 0.004f;       // about -48 dB
      // Only speech teaches the level: breathing, keys and room noise above the gate taught it "a very quiet
      // speaker", the gain climbed towards its top while nobody talked, and the first words came out far too loud
      constexpr f32_t speech = 0.016f;     // about -36 dB
      constexpr f32_t target = 0.09f;      // about -21 dB, where speech sits comfortably
      constexpr f32_t min_gain = 0.35f;
      constexpr f32_t max_gain = 8.f;      // +18 dB
      if (samples <= 0) {
        return norm_gain;
      }
      f64_t sum = 0.0;
      f32_t peak = 0.f;
      for (std::int32_t i = 0; i < samples; ++i) {
        sum += (f64_t)pcm[i] * pcm[i];
        peak = std::max(peak, std::abs(pcm[i]));
      }
      f32_t rms = (f32_t)std::sqrt(sum / samples);
      if (rms > speech) {
        norm_level = norm_level <= 0.f ? rms : norm_level + (rms - norm_level) * (rms > norm_level ? 0.25f : 0.05f);
        f32_t wanted = std::clamp(target / norm_level, min_gain, max_gain);
        norm_gain += (wanted - norm_gain) * (wanted < norm_gain ? 0.2f : 0.03f);
      }
      f32_t gain = norm_gain;
      // and no packet comes out louder than twice the target, whatever the gain has grown to: the first word after a
      // silence can't blast before the gain has come down
      if (rms > gate) {
        gain = std::min(gain, target * 2.f / rms);
      }
      if (peak * gain > 0.97f) {
        gain = 0.97f / peak;
      }
      for (std::int32_t i = 0; i < samples; ++i) {
        pcm[i] *= gain;
      }
      return gain;
    }

uint32_t dynamic_config_t::pick_by_fps(uint32_t at_144, uint32_t at_120, uint32_t at_90, uint32_t at_60, uint32_t below) {
    uint32_t fps = get_target_framerate();
    return fps >= 144 ? at_144 : fps >= 120 ? at_120 : fps >= 90 ? at_90 : fps >= 60 ? at_60 : below;
  }

void frame_pacing_t::mark(std::uint64_t now_ns) {
    std::uint64_t previous = last_ns;
    last_ns = now_ns;
    if (!previous || now_ns <= previous) {
      return;
    }
    std::uint64_t us = (now_ns - previous) / 1000;
    // a pause (a still screen, the stream stopped) isn't a stutter
    if (us > 500'000) {
      return;
    }
    if (usual_us > 0 && us > usual_us * 1.5) {
      uneven.fetch_add(1, std::memory_order_relaxed);
    }
    usual_us = usual_us > 0 ? usual_us * 0.95 + us * 0.05 : (double)us;
    count.fetch_add(1, std::memory_order_relaxed);
    sum_us.fetch_add(us, std::memory_order_relaxed);
    sum_sq.fetch_add(us * us, std::memory_order_relaxed);
    send_debug_t::raise(max_us, us);
  }

std::uint64_t precise_now_ns() {
  return (std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}

void frame_trace_t::maybe_start(std::uint64_t timed_frames) {
    if (timed_frames % 7200 == 1800 && !active.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> lock(mutex);
      for (auto& s : times) {
        s.clear();
      }
      active.store(true, std::memory_order_relaxed);
    }
  }

void frame_trace_t::mark(stage_e stage, std::uint64_t ns) {
    if (!active.load(std::memory_order_relaxed)) {
      return;
    }
    std::lock_guard<std::mutex> lock(mutex);
    auto& s = times[stage];
    if (s.size() < (stage == drawn ? 2 * frames : frames)) {
      s.push_back(ns);
    }
    if (stage == taken && s.size() >= frames) {
      active.store(false, std::memory_order_relaxed);
      write();
    }
  }