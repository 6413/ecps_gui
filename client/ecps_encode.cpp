// The encode thread: captures, encodes and queues the shared screen
#include "gui_std.h" // precompiled, first
#include "app_state.h"
#include "ecps_threads.h"
#include "send_limit.h"

void cancel_capture_open() {
  if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
    rt->screen_encoder.cancel_capture_open();
  }
}

void run_encode_thread() {
  worker_thread_scope_t worker_scope;
  auto* rt = render_thread_ptr.load(std::memory_order_acquire);
  while (!rt) {
    if (app_stopping.load()) {
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    rt = render_thread_ptr.load(std::memory_order_acquire);
  }

  lower_thread_priority();

  uint64_t frame_id = 0;
  bool first_frame = true;
  auto last_idr_time = std::chrono::steady_clock::now();
  auto last_backlog_idr = last_idr_time;
  auto& flow = ecps_backend.share.m_NetworkFlow;

  // one line every few seconds while sharing, says where frames stop: capture, encode or the network
  struct share_stats_t {
    uint64_t read_ok = 0, read_failed = 0, encode_failed = 0, frames = 0, bytes = 0;
    std::chrono::steady_clock::time_point printed = std::chrono::steady_clock::now();
  } stats;
  auto report_stats = [&] {
    auto stamp = std::chrono::steady_clock::now();
    if (stamp - stats.printed < std::chrono::seconds(3)) {
      return;
    }
    stats.printed = stamp;
    fan::print("share: captured", stats.read_ok, "capture_failed", stats.read_failed,
      "encode_failed", stats.encode_failed, "encoded", stats.frames, "(", stats.bytes, "bytes ) udp_packets",
      ecps_backend.stream_udp_packets.load(), "udp_bytes", ecps_backend.stream_udp_bytes.load(),
      "queued", flow.FrameList.Usage());
  };

  // The bitrate viewers' packet loss asks for (share_congestion_t): the chosen one times the scale, set on the
  // encoder from here, the thread that encodes. Back up 10% of the way per second once 3 s passed without a report
  // Automatic bitrate: the encoder tells how hard it squeezed each frame. A picture that loses detail (grass, leaves)
  // gets more, 15% at a time up to the chosen most; an easy one goes back down slowly to the usual rate. Not while
  // viewers lose packets. What was added is an extra: the first loss takes it back, here or at the viewers, and it stays
  // under what was lost at for 2 minutes. Whatever the reason was (a server on Wi-Fi that looks for other access points),
  // less waits to be sent meanwhile
  struct {
    int bitrate = 0; // 0: the usual one
    double sum = 0;
    int count = 0;
    uint64_t second_at = 0, changed_at = 0, easy_since = 0, hard_since = 0, bad_since = 0, line_full_at = 0;
    int line_full = 0;
    uint32_t cuts = 0, bursts = 0;
    uint64_t watched_loss = 0, trip_full = 0, wait_until = 0;
    bool told_up = false;
  } quality;
  // what was sent in the last seconds, for the log when viewers lose packets: a big keyframe or scene change going out
  // in one burst, or just more than the line takes
  struct {
    struct second_t { uint64_t bytes = 0, biggest = 0; int keyframes = 0; bool biggest_key = false; } seconds[4];
    uint64_t at = 0;
    uint64_t total = 0; // bytes, all of them
    void add(uint64_t bytes, bool keyframe) {
      uint64_t now = fan::event::now() / 1'000'000'000ull;
      for (uint64_t i = std::max(at + 1, now >= 3 ? now - 3 : 0); i <= now; ++i) {
        seconds[i % 4] = {};
      }
      at = now;
      total += bytes;
      auto& s = seconds[now % 4];
      s.bytes += bytes;
      s.keyframes += keyframe;
      if (bytes > s.biggest) {
        s.biggest = bytes;
        s.biggest_key = keyframe;
      }
    }
    std::string text() const {
      second_t all;
      for (auto& s : seconds) {
        all.bytes = std::max(all.bytes, s.bytes);
        all.keyframes += s.keyframes;
        if (s.biggest > all.biggest) {
          all.biggest = s.biggest;
          all.biggest_key = s.biggest_key;
        }
      }
      return "last seconds: at most " + fan::number_text(all.bytes * 8 / 1e6, 1) + " Mb in one, biggest frame " +
        fan::number_text(all.biggest / 1024.0, 0) + " KB" + (all.biggest_key ? " (keyframe)" : "") + ", " +
        std::to_string(all.keyframes) + " keyframes, compression " +
        fan::number_text(ecps_backend.share_compression.load(std::memory_order_relaxed), 0);
    }
  } recent;
  auto follow_quality = [&](int usual) {
    auto& encoder = rt->screen_encoder.encoder_;
    auto& congestion = ecps_backend.share_congestion;
    constexpr uint64_t second = 1'000'000'000ull;
    uint64_t now = fan::event::now();
    bool automatic = rt->ecps_gui.stream_settings.bitrate_mode == 0;
    int most = (int)(rt->ecps_gui.stream_settings.max_bitrate_mbps * 1e6f);
    if (automatic) {
      usual = std::min(usual, most);
    }
    most = std::max(usual, most);
    auto mbps = [](int bits) { return fan::number_text(bits / 1e6, 1); };
    int current = automatic ? std::clamp(quality.bitrate, usual, most) : usual;

    // more than the line takes, or the line is in trouble: the raise goes, not the raise and a cut on top of each other
    uint32_t cuts = congestion.cuts.load(std::memory_order_relaxed);
    uint32_t bursts = congestion.bursts.load(std::memory_order_relaxed);
    uint64_t watched_loss = congestion.watched_loss.load(std::memory_order_relaxed);
    // the line filling up shows in the ping seconds before anything is lost
    uint64_t trip_full = congestion.trip_full.load(std::memory_order_relaxed);
    bool slower = trip_full != quality.trip_full && current > usual;
    quality.trip_full = trip_full;
    if (cuts != quality.cuts || bursts != quality.bursts || watched_loss != quality.watched_loss || slower) {
      const char* who = watched_loss != quality.watched_loss ? "the watched stream lost packets" :
        cuts != quality.cuts || bursts != quality.bursts ? "viewers lost packets" : "the ping went up";
      quality.cuts = cuts;
      quality.bursts = bursts;
      quality.watched_loss = watched_loss;
      quality.wait_until = now + 30 * second;
      if (current > usual) {
        quality.line_full = std::max(usual, (int)(current * 0.85));
        quality.line_full_at = now;
        // first only the raise is taken back, below the usual rate it goes when the loss goes on there
        current = usual;
        congestion.scale.store(1.f, std::memory_order_relaxed);
        quality.changed_at = now;
        fan::print("share: " + std::string(who) + ", the raised bitrate goes down to " + mbps(current) + " Mb/s, at most " +
          mbps(quality.line_full) + " for 2 minutes (" + recent.text() + ")");
      }
    }
    if (quality.line_full && now - quality.line_full_at > 120 * second) {
      quality.line_full = 0;
    }
    if (quality.line_full) {
      most = std::max(usual, std::min(most, quality.line_full));
    }

    if (now - quality.second_at >= second) {
      float average = quality.count ? (float)(quality.sum / quality.count) : -1.f;
      // a still picture sends next to no frames: nothing is known then, and nothing changes
      bool known = quality.count >= 5;
      quality.second_at = now;
      quality.sum = 0;
      quality.count = 0;
      ecps_backend.share_compression.store(average, std::memory_order_relaxed);
      // Tarkov's grass at 18 Mb/s is at 27 to 30
      bool hard = known && average > 27.f;
      bool bad = known && average > 30.f;
      bool easy = known && average < 22.f;
      quality.hard_since = hard ? quality.hard_since ? quality.hard_since : now : 0;
      quality.bad_since = bad ? quality.bad_since ? quality.bad_since : now : 0;
      quality.easy_since = easy ? quality.easy_since ? quality.easy_since : now : 0;
      bool line_ok = now >= quality.wait_until && congestion.scale.load(std::memory_order_relaxed) >= 1.f &&
        now - congestion.last_report.load(std::memory_order_relaxed) > 5 * second &&
        now - congestion.trip_long.load(std::memory_order_relaxed) > 5 * second;
      if (automatic && hard && line_ok && current < most && now - quality.hard_since >= second && now - quality.changed_at >= 2 * second) {
        int next = std::min(most, (int)(current * 1.15));
        fan::print("share: hard picture (compression " + fan::number_text(average, 0) + "), bitrate " + mbps(current) +
          " -> " + mbps(next) + " Mb/s");
        current = next;
        quality.changed_at = now;
        quality.told_up = true;
      }
      else if (current > usual && easy && now - quality.easy_since >= 10 * second && now - quality.changed_at >= 5 * second) {
        current = std::max(usual, (int)(current * 0.9));
        quality.changed_at = now;
      }
      if (quality.told_up && current <= usual) {
        quality.told_up = false;
        fan::print("share: the picture is easy again, bitrate back at " + mbps(usual) + " Mb/s");
      }
      // the hint in the settings: bad for 10 s with nothing more to give
      ecps_backend.share_needs_bitrate.store(bad && now - quality.bad_since > 10 * second && (!automatic || current >= most) &&
        !rt->ecps_gui.lossless, std::memory_order_relaxed);
    }
    quality.bitrate = current;
    return current;
  };
  auto follow_congestion = [&] {
    auto& congestion = ecps_backend.share_congestion;
    uint64_t now = fan::event::now();
    static uint64_t last_raise = 0;
    float scale = congestion.scale.load(std::memory_order_relaxed);
    if (scale < 1.f && now >= congestion.hold_until.load(std::memory_order_relaxed) && now - congestion.last_report.load(std::memory_order_relaxed) > 3'000'000'000ull &&
      now - last_raise > 1'000'000'000ull) {
      last_raise = now;
      scale = std::min(1.f, scale + std::max(0.05f, (1.f - scale) * 0.1f));
      congestion.scale.store(scale, std::memory_order_relaxed);
    }
    auto& encoder = rt->screen_encoder.encoder_;
    ecps_backend.share_intra_refresh.store(encoder.uses_intra_refresh(), std::memory_order_relaxed);
    bool lossless = rt->ecps_gui.lossless;
    // Automatic: worked out here every time, so it is right however the size, the frame rate or the mode changed
    // The rate a picture needs is that of its video, everything else counts with all that goes out (send_limit_t)
    int chosen = !lossless && rt->ecps_gui.stream_settings.bitrate_mode == 0 ?
      (int)(dynamic_config_t::get_adaptive_bitrate() * send_limit_t::overhead) : rt->screen_encoder.config_.bitrate;
    if (!lossless) {
      chosen = follow_quality(chosen);
      scale = congestion.scale.load(std::memory_order_relaxed);
    }
    int wanted = std::max(500'000, (int)(chosen * scale));
    ecps_backend.share_bitrate_now.store(wanted, std::memory_order_relaxed);
    {
      static uint64_t window_at = 0, window_total = 0;
      static bool little_before = false;
      if (now - window_at >= 1'000'000'000ull) {
        double bits = (recent.total - window_total) * 8.0 / ((now - window_at) / 1e9);
        bool little = bits < wanted / 3.0;
        congestion.sending_little.store(little || little_before, std::memory_order_relaxed);
        little_before = little;
        window_at = now;
        window_total = recent.total;
      }
    }
    // Not at every small step: NVENC starts over with a keyframe for each change. Dragging the slider made one of almost
    // every frame, several times the bitrate
    static uint64_t bitrate_set_at = 0;
    int active = encoder.active_bitrate();
    int video = (int)(wanted / send_limit_t::overhead);
    if (active > 0 && std::abs(active - video) > video / 50 && now - bitrate_set_at >= 500'000'000ull) {
      bitrate_set_at = now;
      encoder.set_active_bitrate(video);
    }
    // the log: a cut, a burst that was let pass, and being back at the full bitrate. Not every step back up
    static uint32_t told_cuts = 0, told_bursts = 0;
    static bool told_lowered = false;
    uint32_t cuts = congestion.cuts.load(std::memory_order_relaxed);
    uint32_t bursts = congestion.bursts.load(std::memory_order_relaxed);
    auto mbps = [](int bits) { return fan::number_text(bits / 1e6, 1); };
    if (cuts != told_cuts && scale >= 1.f) {
      told_cuts = cuts; // only the raise was taken back, follow_quality said it
    }
    if (cuts != told_cuts) {
      told_cuts = cuts;
      told_lowered = true;
      fan::print("share: " + (congestion.cut_here.load(std::memory_order_relaxed) ? std::string("the upload is slower than the stream") :
        "viewers keep losing packets (" + std::to_string(congestion.last_percent.load(std::memory_order_relaxed)) + "%)") + ", sending at " + mbps(wanted) + " of " + mbps(chosen) + " Mb/s until it stops (" + recent.text() + ")");
    }
    if (bursts != told_bursts) {
      told_bursts = bursts;
      fan::print("share: viewers lost " + std::to_string(congestion.last_percent.load(std::memory_order_relaxed)) +
        "% of packets for a moment, the usual bitrate stays (" +
        (congestion.sending_little.load(std::memory_order_relaxed) ? "a still screen, little is sent, " : "a short burst, ") + std::to_string(bursts) + " so far; " + recent.text() + ")");
    }
    if (told_lowered && scale >= 1.f) {
      told_lowered = false;
      fan::print("share: back at the full " + mbps(chosen) + " Mb/s, viewers lose no packets");
    }
  };

  // The graphics card's memory nearly full while sharing (a game took it): what doesn't fit spills to the computer's
  // memory, the encoder slows down and the stream chokes. The picture is made smaller once (75%), which takes less of
  // the memory and less work, and goes back up when there is room again (game settings lowered). Once a second; the
  // step down needs 3 s of a full card, the step up 15 s of room, so it doesn't swing.
  // It went down 90, 80, 70% before, each step opening the encoder again: every step was a hitch, the opening needed
  // more memory than the smaller picture saved (619 MB grew to 987), on a full card NVENC failed to open and the
  // stream went on with the CPU encoder. And when ECPS takes little of the memory (under 1 GB, the game the rest)
  // a smaller picture frees next to nothing: then nothing is changed
  int gpu_memory_step = 0;
  bool gpu_memory_told_small = false;
  uint64_t gpu_memory_checked = 0, gpu_memory_full_since = 0, gpu_memory_room_since = 0, gpu_memory_changed = 0;
  auto set_gpu_memory_step = [&](int step, const fan::graphics::vram_usage_t* vram) {
    static constexpr float scales[] = {1.f, 0.75f};
    gpu_memory_step = step;
    gpu_memory_changed = fan::event::now();
    rt->screen_encoder.encoder_.set_output_scale(scales[step]);
    ecps_backend.share_gpu_memory_percent.store((int)(scales[step] * 100.f), std::memory_order_relaxed);
    if (vram) {
      fan::print("share: graphics card memory " + std::string(step ? "almost full" : "has room again") + " (ECPS " +
        fan::number_text(vram->used / 1048576.0, 0) + " MB, may use " + fan::number_text(vram->budget / 1048576.0, 0) +
        " MB), sending the picture at " + std::to_string((int)(scales[step] * 100.f)) + "% size");
    }
  };
  auto follow_gpu_memory = [&] {
    uint64_t now = fan::event::now();
    if (now - gpu_memory_checked < 1'000'000'000ull) {
      return;
    }
    gpu_memory_checked = now;
    fan::graphics::vram_usage_t vram;
    if (!fan::graphics::get_vram_usage(vram) || vram.budget == 0) {
      return;
    }
    // "may use" is what the system leaves this program: it shrinks as other programs (the game) take more
    double used = (double)vram.used, budget = (double)vram.budget, mb = 1048576.0;
    bool full = used > budget * 0.92 || budget - used < 256 * mb;
    bool room = used < budget * 0.8 && budget - used > 768 * mb;
    // the whole card's use too, when the driver tells it (NVIDIA): the game's memory shows there directly
    if (vram.card_used) {
      double card = (double)vram.card_used, total = (double)vram.total;
      full = full || card > total * 0.95 || total - card < 300 * mb;
      room = room && card < total * 0.85 && total - card > 1024 * mb;
    }
    if (full) {
      gpu_memory_room_since = 0;
      gpu_memory_full_since = gpu_memory_full_since ? gpu_memory_full_since : now;
      if (gpu_memory_step < 1 && now - gpu_memory_full_since > 3'000'000'000ull && now - gpu_memory_changed > 10'000'000'000ull) {
        if (used >= 1024 * mb) {
          set_gpu_memory_step(gpu_memory_step + 1, &vram);
        }
        else if (!gpu_memory_told_small) {
          gpu_memory_told_small = true;
          fan::print("share: graphics card memory almost full (ECPS " + fan::number_text(used / mb, 0) + " MB, may use " +
            fan::number_text(budget / mb, 0) + " MB), but ECPS takes little of it: a smaller picture wouldn't free "
            "enough, the size stays");
        }
      }
      return;
    }
    gpu_memory_full_since = 0;
    if (!room) {
      gpu_memory_room_since = 0;
      return;
    }
    gpu_memory_room_since = gpu_memory_room_since ? gpu_memory_room_since : now;
    if (gpu_memory_step > 0 && now - gpu_memory_room_since > 15'000'000'000ull && now - gpu_memory_changed > 20'000'000'000ull) {
      set_gpu_memory_step(gpu_memory_step - 1, &vram);
    }
  };

  std::string sent_codec;
  send_limit_t limit;
  // leaves this frame out when more went out than the bitrate allows, see send_limit_t
  auto within_limit = [&] {
    static uint64_t told_at = 0;
    uint64_t now = fan::event::now();
    int bitrate = ecps_backend.share_bitrate_now.load(std::memory_order_relaxed);
    if (rt->ecps_gui.lossless || bitrate <= 0) {
      limit.reset();
      return true;
    }
    bool ok = limit.allows(bitrate / send_limit_t::overhead, now);
    if (limit.kept + limit.left_out >= 300) {
      // a few after a keyframe are nothing to tell
      if (limit.left_out >= 60 && now - told_at > 30'000'000'000ull) {
        told_at = now;
        fan::print("share: the picture needs more than " + fan::number_text(bitrate / 1e6, 1) + " Mb/s even at the strongest compression, " +
          std::to_string(limit.left_out) + " of the last " + std::to_string(limit.kept + limit.left_out) + " frames were left out to stay under it (" + recent.text() + ")");
      }
      limit.kept = limit.left_out = 0;
    }
    return ok;
  };

  bool was_streaming = false, warmed = false;
  while (!app_stopping.load()) {
    rt = render_thread_ptr.load(std::memory_order_acquire);
    if (!rt || rt->should_stop.load()) break;

    if (ecps_backend.is_streaming_to_any_channel()) {
      was_streaming = true;
      if (warmed) {
        warmed = false;
        ecps_backend.share_warms_until.store(0);
      }
      follow_congestion();
      follow_gpu_memory();
    #if ecps_debug_prints >= 1
      report_stats();
    #endif
      if (first_frame) {
        rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
        first_frame = false;
        last_idr_time = std::chrono::steady_clock::now();
      }

      auto now = std::chrono::steady_clock::now();
      auto time_since_idr = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_idr_time);
      // a keyframe now and then repairs what a lost frame broke for a viewer that didn't ask. With intra refresh
      // the picture is renewed all the time anyway, and an extra keyframe would only be the burst it avoids.
      // AV1 gets one every 2 s even then: its keyframe requests are the ones that stopped coming through
      bool av1_codec = rt->screen_encoder.encoder_.get_codec_name().find("av1") != std::string::npos;
      auto keyframe_every = av1_codec ? std::chrono::milliseconds(2000) : std::chrono::milliseconds(5000);
      if (time_since_idr > keyframe_every && (av1_codec || !rt->screen_encoder.encoder_.uses_intra_refresh())) {
        rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
        last_idr_time = now;
      }

    #if !defined(_WIN32)
      // "Change..." while sharing: the next read opens the share dialog again
      if (rt->ecps_gui.capture_reselect.exchange(false)) {
        close_capture(rt->screen_encoder);
      }
    #endif
      // waits for the next frame of the desktop, but a failed read returns at once
      rt->ecps_gui.apply_hdr_light(rt->screen_encoder.mdscr);
      bool read_ok = rt->screen_encoder.screen_read();
    #if defined(_WIN32)
      // the window that was shared closed: stop sharing instead of silently switching the viewers to the desktop
      if (rt->screen_encoder.mdscr.take_target_window_closed()) {
        rt->ecps_gui.stream_source_lost.store(true);
      }
    #else
      if (rt->screen_encoder.capture_lost()) {
        close_capture(rt->screen_encoder);
        rt->ecps_gui.capture_armed = false;
        rt->ecps_gui.stream_source_lost.store(true);
        // the next read would open the share dialog again: until the share has stopped nothing is read
        while (ecps_backend.is_streaming_to_any_channel() && !app_stopping.load() && !rt->should_stop.load()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        continue;
      }
    #endif
      if (!read_ok) {
      #if !defined(_WIN32)
        if (rt->screen_encoder.take_capture_open_failed()) {
          rt->ecps_gui.capture_armed = false;
          // nothing to send: stop the share, or viewers wait on "Loading the stream" for a picture that never comes
          rt->ecps_gui.stream_capture_failed.store(true);
        }
      #endif
        ++stats.read_failed;
        rt->screen_encoder.sleep_thread();
        continue;
      }
      ++stats.read_ok;
      stage_times.capture.add(rt->screen_encoder.capture_time_ns);
    #if defined(_WIN32)
      if (rt->ecps_gui.capture_preview_due()) {
        auto& encoder = rt->screen_encoder;
        const std::uint8_t* frame = encoder.screen_buffer ? encoder.screen_buffer : encoder.mdscr.map_for_cpu(true);
        auto& geometry = encoder.mdscr.Geometry;
        rt->ecps_gui.store_capture_preview_now(frame, geometry.Resolution.x, geometry.Resolution.y, geometry.LineSize);
      }
    #endif
    #if !defined(_WIN32)
      {
        auto& geometry = rt->screen_encoder.mdscr.Geometry;
        rt->ecps_gui.store_capture_preview(rt->screen_encoder.screen_buffer, geometry.Resolution.x, geometry.Resolution.y, geometry.LineSize);
      }
    #endif

      {
        // the encoder is set to a landscape size, a portrait screen squeezed into it comes out stretched.
        // Keep the encoder's orientation the same as the capture's, the pixel count stays what was chosen
        auto& geometry = rt->screen_encoder.mdscr.Geometry;
        auto& encoder_config = rt->screen_encoder.config_;
        if (geometry.Resolution.x > 0 && geometry.Resolution.y > 0 && encoder_config.width > 0 && encoder_config.height > 0) {
          bool capture_portrait = geometry.Resolution.y > geometry.Resolution.x;
          bool encoder_portrait = encoder_config.height > encoder_config.width;
          if (capture_portrait != encoder_portrait) {
            rt->screen_encoder.set_user_resolution(encoder_config.height, encoder_config.width);
            rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
          }
        }
      }

      if (!within_limit()) {
        rt->screen_encoder.sleep_thread();
        continue;
      }

      bool encoded;
      {
        stage_scope_t encode_scope {stage_times.encode};
        encoded = rt->screen_encoder.encode_write();
      }
      if (!encoded) {
        ++stats.encode_failed;
        rt->screen_encoder.sleep_thread();
        continue;
      }

    #if ecps_debug_prints >= 1
      {
        // one-off dump of the captured screen, to tell capture problems from encode/render ones
        static int capture_dump_frame = 0;
        auto& geometry = rt->screen_encoder.mdscr.Geometry;
        if (++capture_dump_frame == 60 && rt->screen_encoder.screen_buffer && geometry.Resolution.x && geometry.Resolution.y) {
          int dump_width = geometry.LineSize ? (int)geometry.LineSize / 4 : (int)geometry.Resolution.x;
          fan::image::write("ecps_capture.png", rt->screen_encoder.screen_buffer,
            fan::vec2i(dump_width, (int)geometry.Resolution.y), 4);
          fan::print("DEBUG: wrote ecps_capture.png (" + std::to_string(geometry.Resolution.x) + "x" +
            std::to_string(geometry.Resolution.y) + ", line size " + std::to_string(geometry.LineSize) + ")");
        }
      }
    #endif

      uint8_t* encoded_data = nullptr;
      size_t encoded_size = rt->screen_encoder.encode_read(&encoded_data);

      if (encoded_size > 0 && encoded_data) {
        if (auto codec = rt->screen_encoder.encoder_.get_codec_name(); codec != sent_codec) {
          if (!sent_codec.empty()) {
            ecps_backend.share_congestion.changed_at.store(fan::event::now(), std::memory_order_relaxed);
          }
          sent_codec = codec;
        }
        ++stats.frames;
        recent.add(encoded_size, rt->screen_encoder.current_packet_.is_keyframe);
        limit.sent(encoded_size);
        if (float squeezed = rt->screen_encoder.encoder_.compression(); squeezed >= 0.f) {
          quality.sum += squeezed;
          ++quality.count;
        }
        ecps_backend.share_frames_encoded.fetch_add(1, std::memory_order_relaxed);
        stats.bytes += encoded_size;
        if (rt->ecps_gui.show_own_stream) {
          ecps_backend.own_preview_pushed_at.store(fan::event::now(), std::memory_order_relaxed);
        }
        if (rt->ecps_gui.show_own_stream &&
          !decode_queue.push(std::vector<uint8_t>(encoded_data, encoded_data + encoded_size))) {
          rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
        }
        // watching someone with the own preview in the corner: your frames go to the corner's own decoder. Its
        // first frame has to be a keyframe, so one is made when the corner starts
        {
          static bool was_corner = false;
          bool corner = rt->ecps_gui.own_in_corner();
          if (corner != was_corner) {
            fan::print(std::string("own preview in the corner: ") + (corner ? "on" : "off"));
          }
          if (corner && !was_corner) {
            rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
          }
          was_corner = corner;
          if (corner && !decode_queue.push(std::vector<uint8_t>(encoded_data, encoded_data + encoded_size), true)) {
            rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
          }
        }

        // encode_write already cleared the force_keyframe flag, the encoded frame is the source of truth
        const bool is_keyframe = rt->screen_encoder.current_packet_.is_keyframe;

        // the frames after this one depend on it, losing it silently would corrupt the picture
        std::unique_lock<std::timed_mutex> frame_list_lock(ecps_backend.share.frame_list_mutex, std::chrono::milliseconds(20));
        if (frame_list_lock.owns_lock()) {
          // a backlog is latency on the viewer side, a keyframe lets the queue be dropped safely
          auto backlog_now = std::chrono::steady_clock::now();
          // a few frames waiting is a burst the sender catches up on, dropping them all for a keyframe is worse:
          // only a queue of about a sixth of a second is let go
          std::size_t backlog_limit = std::max<std::size_t>(dynamic_config_t::get_adaptive_queue_size(),
            dynamic_config_t::get_target_framerate() / 6);
          if (!is_keyframe && flow.FrameList.Usage() > backlog_limit &&
            backlog_now - last_backlog_idr > std::chrono::seconds(1)) {
            rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
            last_backlog_idr = backlog_now;
            send_debug.backlog_idrs.fetch_add(1, std::memory_order_relaxed);
          }

          if (is_keyframe) {
            // a partly sent frame is dropped here, its sequence must not be reused
            auto head = flow.FrameList.GetNodeFirst();
            if (head != flow.FrameList.dst && flow.FrameList[head].SentOffset) {
              ++ecps_backend.share.frame_index;
            }
            send_debug.flushed.fetch_add(flow.FrameList.Usage(), std::memory_order_relaxed);
            while (flow.FrameList.Usage() > 0) {
              flow.FrameList.unlrec(flow.FrameList.GetNodeFirst());
            }
          }

          auto f = &flow.FrameList[flow.FrameList.NewNodeLast()];
          // current_packet_ is only read above, its buffer goes to the queue without a copy
          f->vec = std::move(rt->screen_encoder.current_packet_.data);
          f->SentOffset = 0;
          f->ParitySent = 0;
          f->MadeAt = precise_now_ns();
          f->keyframe = is_keyframe;
          send_debug.queued.fetch_add(1, std::memory_order_relaxed);
          pacing_encoded.mark(precise_now_ns());
          send_debug.queued_bytes_total.fetch_add(f->vec.size(), std::memory_order_relaxed);
          send_debug_t::raise(send_debug.max_queue, flow.FrameList.Usage());
        }
        else {
          rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
          send_debug.lock_misses.fetch_add(1, std::memory_order_relaxed);
        }
      }

      rt->screen_encoder.sleep_thread();
    }
    else {
      if (was_streaming && !ecps_backend.share_comes_back.load()) {
        // stopped: let go of the capture, so the next Start asks which screen or window to share again.
        // A source chosen with "Choose..." is kept, it is what the next share uses
        was_streaming = false;
        limit.reset();
        quality = {};
        quality.cuts = ecps_backend.share_congestion.cuts.load(std::memory_order_relaxed);
        quality.bursts = ecps_backend.share_congestion.bursts.load(std::memory_order_relaxed);
        quality.watched_loss = ecps_backend.share_congestion.watched_loss.load(std::memory_order_relaxed);
        quality.trip_full = ecps_backend.share_congestion.trip_full.load(std::memory_order_relaxed);
        ecps_backend.share_bitrate_now.store(0, std::memory_order_relaxed);
        ecps_backend.share_compression.store(-1.f, std::memory_order_relaxed);
        ecps_backend.share_needs_bitrate.store(false, std::memory_order_relaxed);
        // the next share starts at the full size, the memory is checked again from there
        gpu_memory_told_small = false;
        if (gpu_memory_step != 0) {
          set_gpu_memory_step(0, nullptr);
        }
        gpu_memory_full_since = gpu_memory_room_since = 0;
      #if !defined(_WIN32)
        if (!rt->ecps_gui.capture_armed.load() || rt->screen_encoder.is_camera())
      #endif
        close_capture(rt->screen_encoder);
      }
      first_frame = true;
    #if defined(_WIN32)
      if (fan::event::now() < ecps_backend.share_warms_until.load()) {
        auto& encoder = rt->screen_encoder;
        rt->ecps_gui.apply_hdr_light(encoder.mdscr);
        if (encoder.screen_read() && encoder.encode_write()) {
          std::uint8_t* unsent = nullptr;
          std::size_t unsent_size = encoder.encode_read(&unsent);
          // not sent to anyone, but the own preview's decoder opens with them (own_decoder_warms)
          if (unsent && unsent_size && rt->ecps_gui.own_decoder_warms() && !rt->ecps_gui.own_decoder_ran.load() &&
            !decode_queue.push(std::vector<std::uint8_t>(unsent, unsent + unsent_size), true)) {
            encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
          }
          if (!warmed) {
            fan::print("update: capture and encoder run, the share can start");
          }
          warmed = true;
        }
        encoder.sleep_thread();
        continue;
      }
      if (warmed && !ecps_backend.share_comes_back.load()) {
        warmed = false; // it did not come to a share
        close_capture(rt->screen_encoder);
      }
      if (rt->ecps_gui.capture_preview_wanted.load()) {
        // not sharing, but the preview shows: frames are captured (with the HDR tone mapping) only for it, not
        // encoded, so it shows what would go out
        auto& encoder = rt->screen_encoder;
        if (encoder.screen_read() && rt->ecps_gui.capture_preview_due()) {
          const std::uint8_t* frame = encoder.screen_buffer ? encoder.screen_buffer : encoder.mdscr.map_for_cpu(true);
          auto& geometry = encoder.mdscr.Geometry;
          rt->ecps_gui.store_capture_preview_now(frame, geometry.Resolution.x, geometry.Resolution.y, geometry.LineSize);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(std::max(5, 500 / std::clamp(rt->ecps_gui.preview_fps, 1, 60))));
        continue;
      }
    #endif
    #if !defined(_WIN32)
      if (rt->ecps_gui.capture_reselect.exchange(false)) {
        close_capture(rt->screen_encoder);
      }
      if (rt->ecps_gui.capture_armed.load() && !rt->screen_encoder.is_camera()) {
        // chosen but not shared yet: the first read opens the share dialog, the frames after it only feed the preview
        if (rt->screen_encoder.screen_read()) {
          auto& geometry = rt->screen_encoder.mdscr.Geometry;
          rt->ecps_gui.store_capture_preview(rt->screen_encoder.screen_buffer, geometry.Resolution.x, geometry.Resolution.y, geometry.LineSize);
        }
        else if (rt->screen_encoder.capture_lost()) {
          close_capture(rt->screen_encoder);
          rt->ecps_gui.capture_armed = false;
        }
        else if (rt->screen_encoder.take_capture_open_failed()) {
          // the portal dialog was cancelled: stay cancelled instead of asking again every 100 ms
          rt->ecps_gui.capture_armed = false;
        }
        // screen_read waits for a frame itself; this only keeps a broken capture from spinning
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        continue;
      }
    #endif
      rt->screen_encoder.poll_source();
      if (rt->screen_encoder.is_camera()) {
        close_capture(rt->screen_encoder);
      }
      const int fps = std::max<int>(rt->screen_encoder.config_.frame_rate, 1);
      const auto sleep_time = std::chrono::microseconds(1000000 / fps);
      std::this_thread::sleep_for(sleep_time);
    }
  }
}
