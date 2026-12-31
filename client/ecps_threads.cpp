// The render thread, the decode thread and the two event-loop tasks main starts
#include "gui_std.h" // precompiled, first
// before the import: clang takes a header the module has too only in this order
#include "startup_time.h"
#include "app_state.h"
#include "ecps_threads.h"


extern double sound_devices_ms; // gui_audio.cpp

void run_render_thread(std::promise<void>& render_thread_promise) {
  render_thread_t render_thread_instance;

  render_thread_ptr.store(&render_thread_instance, std::memory_order_release);
  render_thread_ready.store(true, std::memory_order_release);
  render_thread_promise.set_value();

  while (!render_thread_instance.screen_decoder.is_initialized() &&
    !render_thread_instance.should_stop.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  fan::print("startup: decoder ready, drawing starts at " + std::to_string(startup_ms()) + " ms");
  bool picture_came = false;
  // the longest time the watched picture stood still in the first seconds after an update
  updater_t::pause_t picture_stood;
  std::chrono::steady_clock::time_point picture_stood_from{};
  auto own_window = [&]() -> std::uintptr_t {
  #if defined(_WIN32)
    return (std::uintptr_t)render_thread_instance.engine.window.get_win32_handle();
  #else
    return 0;
  #endif
  };
  while (!render_thread_instance.engine.should_close() && !render_thread_instance.should_stop.load()) {
    auto loop_from = std::chrono::steady_clock::now();
    {
      std::lock_guard<std::mutex> lock(render_thread_instance.screen_decoder.mutex);
      for (auto& i : render_thread_instance.screen_decoder.graphics_queue) {
        i();
      }
      render_thread_instance.screen_decoder.graphics_queue.clear();
    }
    {
      std::lock_guard<std::mutex> lock(render_thread_instance.own_decoder.mutex);
      for (auto& i : render_thread_instance.own_decoder.graphics_queue) {
        i();
      }
      render_thread_instance.own_decoder.graphics_queue.clear();
    }
    if (render_thread_instance.ecps_gui.wait_for_comeback()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }

    // the corner preview: your own frames into their own picture, the same way as the watched stream's
    {
      auto& rti = render_thread_instance;
      static fan::graphics::screen_decode_t::decode_data_t own_shown;
      if (!rti.ecps_gui.own_in_corner()) {
        // frames still waiting are dropped with the picture, the next corner starts from a keyframe
        while (rti.own_latest_frame.take(own_shown, false)) {}
        if (rti.own_frame.get_image() != rti.engine.default_texture) {
          rti.own_frame.set_image(rti.engine.default_texture);
          rti.own_frame.set_size(fan::vec2(0, 0));
        }
      }
      else if (rti.own_latest_frame.take(own_shown, rti.engine.window.is_focused())) {
        auto uploaded = ecps_expected_sync([&] {
          if (own_shown.gpu_slot >= 0) {
            bool shown = rti.own_decoder.show_gpu_frame(own_shown, rti.own_frame);
            static int told = 0;
            if (told < 2 && (told == 0 || !shown)) {
              ++told;
              fan::print(std::string("own preview in the corner: GPU frame ") + (shown ? "shown" : "could not be shown"));
            }
            if (shown) {
              rti.own_frame.set_tc_size(fan::vec2(1, 1));
            }
          }
          else {
            std::array<void*, 4> planes;
            for (size_t i = 0; i < planes.size(); ++i) {
              planes[i] = own_shown.data[i].empty() ? nullptr : own_shown.data[i].data();
            }
            // the picture's shader is one for all of them, set by the format last uploaded: the watched stream comes
            // as NV12 from the graphics card, so a 3 plane frame here would switch it and one of the two is drawn
            // wrong (dark, green). Its U and V go into one NV12 plane, rows as wide as the Y plane's
            std::uint8_t own_format = own_shown.pixel_format;
            static std::vector<std::uint8_t> own_uv;
            if (own_format == fan::graphics::image_format_e::yuv420p && planes[1] && planes[2]) {
              std::uint32_t y_stride = own_shown.stride[0].x;
              std::uint32_t chroma_w = (own_shown.image_size.x + 1) / 2;
              std::uint32_t chroma_h = (own_shown.image_size.y + 1) / 2;
              std::uint32_t u_stride = own_shown.stride[1].x;
              std::uint32_t v_stride = own_shown.stride[2].x;
              if (chroma_w * 2 <= y_stride + 1 && (std::size_t)u_stride * (chroma_h - 1) + chroma_w <= own_shown.data[1].size() &&
                (std::size_t)v_stride * (chroma_h - 1) + chroma_w <= own_shown.data[2].size()) {
                own_uv.resize((std::size_t)y_stride * chroma_h + 1);
                const std::uint8_t* u = own_shown.data[1].data();
                const std::uint8_t* v = own_shown.data[2].data();
                for (std::uint32_t r = 0; r < chroma_h; ++r) {
                  std::uint8_t* out = own_uv.data() + (std::size_t)r * y_stride;
                  const std::uint8_t* ur = u + (std::size_t)r * u_stride;
                  const std::uint8_t* vr = v + (std::size_t)r * v_stride;
                  for (std::uint32_t x = 0; x < chroma_w; ++x) {
                    out[x * 2] = ur[x];
                    out[x * 2 + 1] = vr[x];
                  }
                }
                planes[1] = own_uv.data();
                planes[2] = nullptr;
                own_format = fan::graphics::image_format_e::nv12;
              }
            }
            rti.own_frame.set_tc_size(fan::vec2((f32_t)own_shown.image_size.x / own_shown.stride[0].x, 1));
            rti.own_frame.reload(own_format, planes.data(),
              fan::vec2ui(own_shown.stride[0].x, own_shown.image_size.y));
            // the CPU frame as it went up, for a preview that shows dark, green or the empty pattern: the first few,
            // then every 10 s. Brightness is the Y plane's average over a few rows (0 black, 255 white)
            static int cpu_told = 0;
            static auto cpu_told_at = std::chrono::steady_clock::time_point();
            auto cpu_now = std::chrono::steady_clock::now();
            if (cpu_told < 3 || cpu_now - cpu_told_at > std::chrono::seconds(10)) {
              ++cpu_told;
              cpu_told_at = cpu_now;
              std::uint64_t sum = 0, count = 0;
              const auto& y = own_shown.data[0];
              std::size_t row = own_shown.stride[0].x;
              for (std::uint32_t r = 0; row && r < own_shown.image_size.y; r += std::max(1u, own_shown.image_size.y / 8)) {
                for (std::size_t x = 0; x < own_shown.image_size.x && r * row + x < y.size(); x += 16) {
                  sum += y[r * row + x];
                  ++count;
                }
              }
              std::string text = "own preview in the corner: CPU frame format " + std::to_string((int)own_shown.pixel_format) +
                " size " + std::to_string(own_shown.image_size.x) + "x" + std::to_string(own_shown.image_size.y) + ", planes";
              for (std::size_t i = 0; i < 4; ++i) {
                text += " [" + std::to_string(own_shown.stride[i].x) + " stride, " + std::to_string(own_shown.data[i].size()) + " bytes]";
              }
              text += ", brightness " + std::to_string(count ? sum / count : 0);
              text += std::string(", image ") + (rti.own_frame.get_image() == rti.engine.default_texture ? "EMPTY (default texture)" : "set");
              text += ", drawn size " + std::to_string((int)rti.own_frame.get_size().x) + "x" + std::to_string((int)rti.own_frame.get_size().y);
              fan::print(text);
            }
          }
        });
        (void)uploaded;
      }
    }

    // uploaded outside the lock, the decoder doesn't wait for the gpu
    static fan::graphics::screen_decode_t::decode_data_t shown_frame;
  #if defined(_WIN32)
    if (render_thread_instance.engine.window.is_focused() && render_thread_instance.engine.get_vsync() &&
      render_thread_instance.engine.target_fps <= 0) {
      display_phase.on_draw(precise_now_ns());
    }
  #endif
    frame_trace.mark(frame_trace_t::drawn, precise_now_ns());
    static std::uint64_t shown_came = 0;
    if (render_thread_instance.engine.window.frame_drawn_ns && shown_came) {
      delay_meter.frame_shown(std::exchange(shown_came, 0), render_thread_instance.engine.window.frame_drawn_ns);
    }
    std::uint64_t came = 0;
    bool low_delay = ecps_backend.view_low_delay.load(std::memory_order_relaxed);
    if (render_thread_instance.latest_frame.take(shown_frame,
      render_thread_instance.engine.window.is_focused() && !low_delay, &came, low_delay)) {
      picture_came = picture_came || render_thread_instance.ecps_gui.watch_active;
      render_thread_instance.host_cursor.picture_shown(came, precise_now_ns());
      frame_trace.mark(frame_trace_t::taken, precise_now_ns());
      // on the screen once this frame is drawn, where that is known
      if (!render_thread_instance.engine.window.frame_drawn_ns) {
        delay_meter.frame_shown(came, precise_now_ns());
      }
      shown_came = came;
      static fan::time::timer display_fps_timer(1e+9, true);
      static int display_frame_count = 0;

      display_frame_count++;
      pacing_shown.mark(precise_now_ns());
      render_thread_instance.ecps_gui.picture_at = std::chrono::steady_clock::now();
      updater.picture_drawn();
      if (picture_stood_from != std::chrono::steady_clock::time_point{}) {
        picture_stood.mark(picture_stood_from);
      }
      if (display_fps_timer.elapsed() >= 1e+9) {
        render_thread_instance.displayed_fps = static_cast<float>(display_frame_count) * 1e+9 / display_fps_timer.elapsed();
        display_frame_count = 0;
        display_fps_timer.restart();
      }

      if (ecps_backend.did_just_join && !ecps_backend.is_current_user_host_of_channel(ecps_backend.channel_info.back().channel_id)) {
        render_thread_instance.ecps_gui.window_handler.main_tab = 1;
        ecps_backend.did_just_join = false;
      }

    #if ecps_flicker_debug
      {
        // what the picture is made of changing between frames (size, pixel format, GPU or CPU frame) is a flicker
        static fan::vec2ui last_size {};
        static int last_format = -1;
        static bool last_gpu = false;
        static auto last_shown = std::chrono::steady_clock::now();
        auto shown_now = std::chrono::steady_clock::now();
        bool gpu = shown_frame.gpu_slot >= 0;
        fan::vec2ui size((uint32_t)shown_frame.image_size.x, (uint32_t)shown_frame.image_size.y);
        if (size != last_size || (int)shown_frame.pixel_format != last_format || gpu != last_gpu) {
          ecps_flick("picture now {}x{}, format {}, {} (was {}x{}, format {}, {})", size.x, size.y,
            (int)shown_frame.pixel_format, gpu ? "GPU frame" : "CPU frame", last_size.x, last_size.y, last_format,
            last_gpu ? "GPU frame" : "CPU frame");
          last_size = size;
          last_format = (int)shown_frame.pixel_format;
          last_gpu = gpu;
        }
        double gap = std::chrono::duration<double, std::milli>(shown_now - last_shown).count();
        if (gap > 150.0 && gap < 30000.0) {
          ecps_flick("{:.0f} ms between two shown frames", gap);
        }
        last_shown = shown_now;
      }
    #endif
      std::array<void*, 4> planes;
      for (size_t i = 0; i < planes.size(); ++i) {
        planes[i] = shown_frame.data[i].empty() ? nullptr : shown_frame.data[i].data();
      }
      auto uploaded = ecps_expected_sync([&] {
        stage_scope_t upload_scope {stage_times.upload};
        if (shown_frame.gpu_slot >= 0) {
          // decoded on the GPU and still there: copied inside the GPU into the picture, rows tightly packed
          if (render_thread_instance.screen_decoder.show_gpu_frame(shown_frame, render_thread_instance.network_frame)) {
            render_thread_instance.network_frame.set_tc_size(fan::vec2(1, 1));
          }
        }
        else {
          render_thread_instance.network_frame.set_tc_size(fan::vec2((f32_t)shown_frame.image_size.x / shown_frame.stride[0].x, 1));
          render_thread_instance.network_frame.reload(
            shown_frame.pixel_format,
            planes.data(),
            fan::vec2ui(shown_frame.stride[0].x, shown_frame.image_size.y)
          );
        }
      });
      if (!uploaded) {
      #if ecps_debug_prints >= 1
        ecps_print_throttled("RENDER: frame upload failed: {}", uploaded.error());
      #endif
      }
    }

    // hidden unless the stream view places it this frame (setup_network_frame): another tab, or no stream view,
    // would leave it drawn where it last was
    if (render_thread_instance.own_frame.get_size() != fan::vec2(0, 0)) {
      render_thread_instance.own_frame.set_size(fan::vec2(0, 0));
    }
    static bool first_drawn = false;
    std::int64_t frame_began = first_drawn ? 0 : startup_ms();
    auto& own_gui = render_thread_instance.ecps_gui;
    bool takes_place = first_drawn && own_gui.takes_over() && (render_thread_instance.engine.window.flags & fan::window_t::flags::hidden) &&
      own_gui.took_over(picture_came);
    if (takes_place) {
      updater_t::window_cloak(own_window(), true);
    #if !defined(_WIN32)
      // as the old one's window is now, that can have changed since this one started
      bool focused = update_swap().old_focused();
      // KDE on Wayland puts it where the old one is and leaves the focus where it was. Elsewhere on Wayland it opens
      // where one is working now
      bool placed = render_thread_instance.engine.window.take_place_of(update_swap().old_process());
      if (render_thread_instance.engine.window.is_wayland()) {
        fan::print(std::string("update: ") + (placed ? "KDE puts the new window where the old one is" : "the desktop picks the place of the new window"));
      }
      updater.minimize_after_restart = !focused && !placed;
      updater.restarted_at = std::chrono::steady_clock::now();
      render_thread_instance.engine.window.set_focus_on_show(focused);
    #endif
      render_thread_instance.engine.window.flags &= ~fan::window_t::flags::hidden; // opens with the frame drawn now
    }
    // a few pictures drawn into the open but cloaked window, then it comes on the screen complete
    static int cloaked_frames = 0;
    cloaked_frames = takes_place ? 1 : cloaked_frames ? cloaked_frames + 1 : 0;
    auto draw_from = std::chrono::steady_clock::now();
    auto contents_done = draw_from;
    sound_devices_ms = 0;
    render_thread_instance.render([&] { contents_done = std::chrono::steady_clock::now(); });
    // a slow frame in the first seconds after an update: which part of it took the time
    static std::chrono::steady_clock::time_point tell_slow_until{}, drawn_before{};
    {
      auto drawn = std::chrono::steady_clock::now();
      static int told_slow = 0;
      if (drawn < tell_slow_until && drawn - drawn_before > std::chrono::milliseconds(50) && told_slow++ < 10) {
        auto ms = [](auto from, auto to) { return std::to_string((int)std::chrono::duration<double, std::milli>(to - from).count()); };
        fan::print("update: a frame took " + ms(drawn_before, drawn) + " ms, it began " + ms(tell_slow_until - std::chrono::seconds(5), drawn_before) +
          " ms after the window showed: waiting for its time " + ms(drawn_before, loop_from) +
          ", the pictures " + ms(loop_from, draw_from) + ", the graphics card before it " + ms(draw_from, updater.contents_from) +
          ", the window's contents " + ms(updater.contents_from, contents_done) + " (listing sound devices " +
          std::to_string((int)sound_devices_ms) + "), drawing " + ms(contents_done, drawn));
      }
      drawn_before = drawn;
    }
    // the longest time between two frames just after the window took over: a pause there is what one sees of an update
    static std::chrono::steady_clock::time_point shown_at{}, frame_at{};
    static double longest_pause = 0;
    // and the text: a frame with far fewer letters than the one before the window showed is text gone for a moment
    static std::uint32_t letters_first = 0, letters_least = 0, letters_last = 0, fonts_first = 0;
    static int frames_shown = 0, least_at = 0, frames_few = 0;
    // which part of the window: its letters when it showed, in the frame with the least, and after a second
    using letters_t = std::vector<std::pair<std::string, std::uint32_t>>;
    static letters_t windows_first, windows_least;
    if (shown_at != std::chrono::steady_clock::time_point{}) {
      auto frame_now = std::chrono::steady_clock::now();
      longest_pause = std::max(longest_pause, std::chrono::duration<double, std::milli>(frame_now - frame_at).count());
      frame_at = frame_now;
      letters_last = gui::drawn_letters();
      ++frames_shown;
      if (letters_last < letters_least) {
        letters_least = letters_last;
        windows_least = gui::drawn_letters_by_window();
        least_at = frames_shown;
      }
      frames_few += letters_last < letters_first * 0.8;
      if (frame_now - shown_at > std::chrono::seconds(1)) {
        shown_at = {};
        fan::print("update: longest pause between two frames in the first second: " + std::to_string((int)longest_pause) + " ms");
        fan::print("update: letters drawn: " + std::to_string(letters_first) + " when it showed, least " + std::to_string(letters_least) +
          " in frame " + std::to_string(least_at) + ", " + std::to_string(letters_last) + " after a second, " + std::to_string(frames_few) +
          " of " + std::to_string(frames_shown) + " frames had far fewer, fonts made again " + std::to_string(gui::fonts_generation() - fonts_first) + " times");
        std::map<std::string, std::array<std::uint32_t, 3>> parts;
        const letters_t* times[] = {&windows_first, &windows_least};
        for (int i = 0; i < 2; ++i) {
          for (const auto& [name, letters] : *times[i]) {
            parts[name][i] += letters;
          }
        }
        for (const auto& [name, letters] : gui::drawn_letters_by_window()) {
          parts[name][2] += letters;
        }
        for (const auto& [name, letters] : parts) {
          if (letters[0] != letters[1] || letters[1] != letters[2]) {
            fan::print("update: letters in " + name.substr(0, 90) + ": " + std::to_string(letters[0]) + ", least " + std::to_string(letters[1]) + ", then " + std::to_string(letters[2]));
          }
        }
      }
    }
    if (picture_stood_from != std::chrono::steady_clock::time_point{} &&
      std::chrono::steady_clock::now() - picture_stood_from > std::chrono::seconds(4)) {
      picture_stood.mark(picture_stood_from); // one still standing counts too
      picture_stood_from = {};
      fan::print("update: the watched picture stood still for at most " + picture_stood.text());
    }
    if (cloaked_frames > 0 && cloaked_frames < 4) {
      // not on the screen yet. Its place among the other windows: right under the old version's
    #if defined(_WIN32)
      if (cloaked_frames == 1) {
        HWND old_window = update_swap().other_window();
        bool placed = update_swap_t::place_under((HWND)own_window(), old_window);
        updater.old_window = placed ? (std::uintptr_t)old_window : 0;
        fan::print(std::string("update: the new window ") + (placed ? "is right under the old one" : "stays where Windows put it"));
      }
    #endif
    }
    else if (cloaked_frames) {
      cloaked_frames = 0;
    #if defined(_WIN32)
      if (updater.old_window) {
        // once more: a window may have been clicked meanwhile
        update_swap_t::place_under((HWND)own_window(), (HWND)updater.old_window);
      }
    #endif
      updater_t::window_cloak(own_window(), false);
      shown_at = frame_at = std::chrono::steady_clock::now();
      tell_slow_until = shown_at + std::chrono::seconds(5);
      if (own_gui.watch_active) {
        picture_stood.last = picture_stood_from = shown_at;
      }
      letters_first = letters_least = gui::drawn_letters();
      windows_first = windows_least = gui::drawn_letters_by_window();
      fonts_first = gui::fonts_generation();
      update_swap().shown();
      own_gui.joins_beside = false; // sound, voice and the share start now
      updater_t::print_place("new", own_window());
      fan::print("update: took the old version's place " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - own_gui.took_over_at).count()) + " ms after it said go");
    }
    else if (!first_drawn && own_gui.takes_over()) {
      // all that takes long is done, the first picture too. The video background as well: the window would come up
      // without the one the old version shows
      if (auto& video = own_gui.background_video) {
        video->wait_loaded();
      }
      fan::print("update: ready beside the old version at " + std::to_string(startup_ms()) + " ms");
      update_swap().wait_go(std::chrono::seconds(10));
      own_gui.take_over();
    }
    else if (!own_gui.share_told && own_gui.takes_over() && !own_gui.joins_beside && !(render_thread_instance.engine.window.flags & fan::window_t::flags::hidden) &&
      !own_gui.resume_share.active && (!ecps_backend.is_streaming_to_any_channel() || send_debug.queued_bytes_total.load(std::memory_order_relaxed) > 0)) {
      own_gui.share_told = true;
      update_swap().shares(); // the old version stops sharing now
      fan::print("update: its own share runs, " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - own_gui.took_over_at).count()) + " ms after the old version said go");
    }
    else if (own_gui.takes_over() && update_swap().is_gone() && !(render_thread_instance.engine.window.flags & fan::window_t::flags::hidden)) {
      own_gui.old_version_left();
      updater_t::old_version_gone(own_window());
      render_thread_instance.engine.window.end_take_place();
      update_swap().close();
    }
    // the first frame drawn: how long the start took until the window showed, and the first frame's own share
    if (!first_drawn) {
      first_drawn = true;
      std::int64_t shown = startup_ms();
      fan::print(std::string(render_thread_instance.ecps_gui.takes_over() ? "first picture" : "window shown") + " at " + std::to_string(shown) + " ms (the first frame took " + std::to_string(shown - frame_began) + " ms)");
      std::uint64_t cursor = 0;
      std::string steps;
      for (const auto& entry : fan::dump_memory_logs_since(cursor)) {
        // "<step> took: <ms> ms", those under a millisecond left out
        if (auto at = entry.msg.find("took:"); at != std::string::npos && std::strtod(entry.msg.c_str() + at + 5, nullptr) >= 1.0) {
          steps += (steps.empty() ? "" : ", ") + entry.msg;
        }
      }
      fan::print("startup: the engine's steps: " + steps);
    }
    notify_sounds.tick(render_thread_instance.ecps_gui.stream_settings.notify_volume);
    {
      static auto second_start = std::chrono::steady_clock::now();
      static auto last_frame = second_start;
      static int frames = 0;
      static f32_t slowest_ms = 0.f;
      auto now = std::chrono::steady_clock::now();
      f32_t frame_ms = std::chrono::duration<f32_t, std::milli>(now - last_frame).count();
      if (frame_ms > 60.f && frame_ms < 30000.f) {
        ecps_flick("window draw took {:.0f} ms (upload {:.1f} ms, decode {:.1f} ms, smoothed)", frame_ms,
          stage_times.upload.ms.load(), stage_times.decode.ms.load());
      }
      slowest_ms = std::max(slowest_ms, frame_ms);
      last_frame = now;
      ++frames;
      f32_t seconds = std::chrono::duration<f32_t>(now - second_start).count();
      if (seconds >= 1.f) {
        draw_rate.fps.store(frames / seconds, std::memory_order_relaxed);
        draw_rate.slowest_ms.store(slowest_ms, std::memory_order_relaxed);
        render_thread_instance.ecps_gui.update_screen_awake();
        frames = 0;
        slowest_ms = 0.f;
        second_start = now;
      }
    }

    // In the background (another program in front, a game for example), the window draws only as often as the
    // stream needs, with room to spare: every decoded frame still shows, and the rest of the monitor's refresh
    // rate (165 draws a second on a 165 Hz screen) is GPU time left to the game. The Target Framerate setting caps
    // it in front too: the engine's own frame timer isn't used, this thread draws the frames
    {
      static auto last_draw = std::chrono::steady_clock::now();
      auto at_fps = [](f64_t fps) {
        return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<f64_t>(1.0 / fps));
      };
      // the Target Framerate setting: never sooner than this
      if (int target = render_thread_instance.engine.target_fps; target > 0) {
        std::this_thread::sleep_until(last_draw + at_fps(target));
      }
      // In front it follows the settings (Target Framerate, vsync). The window's draws keep the normal GPU priority,
      // only the capture's device is raised (wgc::raise_gpu_priority), so they never go ahead of a game's frames
      bool background = !render_thread_instance.engine.window.is_focused();
    #if defined(__linux__)
      // With vsync the driver waits for the compositor before each new frame, and a compositor can stop asking for
      // frames (the window behind a game or on another workspace, and on Wayland also in front, after sending a chat
      // message): the draw then waited until something rebuilt the swap chain (Alt+Enter), the window stood still.
      // On Wayland vsync never waits (mailbox, Wayland doesn't tear anyway) and the draws are paced here to the
      // screen's refresh rate. On X11 vsync is off in the background, where the draws are paced below anyway
      if (render_thread_instance.engine.window.is_wayland()) {
        static bool without_waiting = false;
        if (!without_waiting) {
          render_thread_instance.engine.set_vsync_without_waiting(true);
          without_waiting = true;
        }
        if (!background && render_thread_instance.engine.get_vsync() && render_thread_instance.engine.target_fps <= 0) {
          static auto refresh_checked = std::chrono::steady_clock::time_point{};
          static int refresh = 60;
          auto now = std::chrono::steady_clock::now();
          if (now - refresh_checked > std::chrono::seconds(2)) {
            refresh = render_thread_instance.engine.window.get_refresh_rate();
            refresh_checked = now;
          }
          std::this_thread::sleep_until(last_draw + at_fps((f64_t)refresh));
        }
      }
      else {
        static bool vsync_dropped = false;
        static bool vsync_setting = true;
        if (background && !vsync_dropped) {
          vsync_setting = render_thread_instance.engine.get_vsync();
          if (vsync_setting) {
            render_thread_instance.engine.set_vsync(false);
          }
          vsync_dropped = true;
        }
        else if (!background && vsync_dropped) {
          if (vsync_setting) {
            render_thread_instance.engine.set_vsync(true);
          }
          vsync_dropped = false;
        }
      }
    #endif
      if (background) {
        // a video background plays at its own rate also behind other windows (not while minimized)
        f64_t least_fps = 20.0;
        if (auto& video = render_thread_instance.ecps_gui.background_video;
          video && !render_thread_instance.engine.window.is_minimized()) {
          least_fps = std::clamp((f64_t)video->fps.load(), 20.0, 60.0);
        }
        // While sharing, the wait is cut in pieces to send where the pointer is: it was sent once per draw, so the
        // viewers saw it move 30 times a second when this window was behind another one
        auto with_pointer = [&](auto end, auto wait) {
          while (ecps_backend.is_streaming_to_any_channel()) {
            auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(12);
            if (until >= end) {
              break;
            }
            if (wait(until)) {
              return;
            }
            render_thread_instance.ecps_gui.update_host_cursor();
          }
          wait(end);
        };
        f32_t stream_fps = render_thread_instance.ecps_gui.debug_sample.decoded_fps;
        if (stream_fps > 1.f) {
          // a stream playing: drawn when its next frame arrives, so exactly as often as it has frames (a fixed 1.25x
          // timer drew 80 times a second for 60 and showed each frame up to a tick late), and at least 20 times a
          // second for the rest of the window. Never more than 240, a burst of frames is shown as they come
          std::this_thread::sleep_until(last_draw + at_fps(240.0));
          with_pointer(last_draw + at_fps(least_fps), [&](auto until) { return render_thread_instance.latest_frame.wait(until); });
        }
        else {
          with_pointer(last_draw + at_fps(std::max(30.0, least_fps)), [](auto until) {
            std::this_thread::sleep_until(until);
            return false;
          });
        }
      }
      last_draw = std::chrono::steady_clock::now();
    }

    std::this_thread::yield();
  }

  // the workers hold a pointer to render_thread_instance, it may only go away after they did
  stop_worker_threads();
  render_thread_ptr.store(nullptr, std::memory_order_release);
  render_thread_ready.store(false, std::memory_order_release);
}

void run_decode_thread() {
  worker_thread_scope_t worker_scope;
  auto* rt = render_thread_ptr.load(std::memory_order_acquire);
  while (!rt || !rt->screen_decoder.is_initialized()) {
    if (app_stopping.load()) {
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    rt = render_thread_ptr.load(std::memory_order_acquire);
  }

  lower_thread_priority();

  std::vector<uint8_t> frame;
  auto view_report_time = std::chrono::steady_clock::now();
  uint64_t view_reported_packets = 0;
  while (!app_stopping.load()) {
    rt = render_thread_ptr.load(std::memory_order_acquire);
    if (!rt || rt->should_stop.load()) break;

  #if ecps_debug_prints >= 1
    // while something is being received, one line every few seconds says how far the frames get
    if (auto stamp = std::chrono::steady_clock::now(); stamp - view_report_time >= std::chrono::seconds(3)) {
      view_report_time = stamp;
      uint64_t packets = ecps_backend.view_udp_packets.load();
      if (packets != view_reported_packets) {
        view_reported_packets = packets;
        fan::print("view: udp_packets", packets, "udp_bytes", ecps_backend.view_udp_bytes.load(),
          "frames_assembled", ecps_backend.view_frames_assembled.load(),
          "decoded", ecps_backend.view_frames_decoded.load(),
          "decode_failed", ecps_backend.view_decode_failed.load());
      }
    }
  #endif

    bool own = false;
    if (decode_queue.pop(frame, own)) {
      if (own) {
        decode_own_frame(rt, frame);
      }
      else {
        stage_scope_t decode_scope {stage_times.decode};
        rt->screen_decoder.more_waiting.store(ecps_backend.view_low_delay.load(std::memory_order_relaxed) && decode_queue.more_due(),
          std::memory_order_relaxed);
        decode_frame(rt, frame);
      }
    }
  }
}

// one pass over the gui's backend_queue() work, run on the network thread: a few tasks, or a 1 ms sleep when none
static fan::event::task_t queue_pass(render_thread_t* rt) {
    constexpr size_t MAX_BATCH_SIZE = 4;
    std::vector<std::function<fan::event::task_t()>> local_tasks;

    {
      // backend_queue() pushes under task_queue_mutex, from the gui and the network thread
      std::lock_guard<std::mutex> task_lock(rt->ecps_gui.task_queue_mutex);
      if (!rt->ecps_gui.task_queue.empty()) {
        size_t batch_size = std::min(rt->ecps_gui.task_queue.size(), MAX_BATCH_SIZE);
        auto first = rt->ecps_gui.task_queue.begin();
        local_tasks.assign(std::make_move_iterator(first), std::make_move_iterator(first + batch_size));
        rt->ecps_gui.task_queue.erase(first, first + batch_size);
      }
    }

    for (const auto& f : local_tasks) {
      if (auto done = co_await ecps_expected(f()); !done) {
        fan::print("error: " + done.error());
      }
    }

    if (local_tasks.empty()) {
      co_await fan::co_sleep(1);
    }
  }

// The queue's task for the whole run. It was an idle handle, run on every pass of the event loop, which kept the
// loop from ever waiting: a whole CPU core busy all the time, taken from the game being shared. Now it sleeps 1 ms
// when there is nothing to do, queued work still starts within a millisecond
fan::event::task_t idle_task() {
  while (true) {
    auto* rt = render_thread_ptr.load(std::memory_order_acquire);
    if (rt && rt->should_stop.load()) {
      co_return;
    }
    if (!rt) {
      co_await fan::co_sleep(1);
    }
    else {
      co_await queue_pass(rt);
    }
  }
}

fan::event::runv_t<bool> network_tick() {
  // lost video packets are asked for and given up on with time, not only when the next packet comes
  ecps_backend.view.assembler.set_rtt_ms(ecps_backend.ping_ms);
  ecps_backend.view.assembler.poll(fan::event::now());
  ecps_backend.view.SyncStats();
  ecps_backend.arrivals.next_version_here = updater.staying.load(std::memory_order_relaxed);
  ecps_backend.arrivals_tick(fan::event::now());
  co_await audio_share.send_pending();
  // voice's joins and probes wait on the server's answers over the connection. Awaited here they held up everything
  // after them in the tick, the video sending too: after a reconnect on a slow link the voice rejoin hung, and the
  // shared screen stopped going out (no packets sent, every frame thrown away). So voice runs as its own task, one
  // at a time, next to the tick
  static std::optional<fan::event::task_t> voice_task;
  if (voice_chat.has_work() && (!voice_task || voice_task->done())) {
    voice_task.emplace(voice_chat.sync());
  }
  auto* rt = render_thread_ptr.load(std::memory_order_acquire);
  if (rt) {
    if (rt->ecps_gui.window_handler.auto_refresh) {
      static fan::time::timer refresh_timer(rt->ecps_gui.window_handler.refresh_interval * 2e+9, true);
      if (refresh_timer.finished()) {
        // the user list of the open channel needs refreshing too, otherwise
        // people who join after it was opened never show up
        auto selected_channel_id = rt->ecps_gui.selected_channel_id;
        rt->ecps_gui.backend_queue([selected_channel_id]() -> fan::event::task_t {
          if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
            co_return;
          }
          if (selected_channel_id.i != (uint16_t)-1) {
            (void)co_await ecps_expected(ecps_backend.request_channel_session_list(selected_channel_id));
          }
        });
        refresh_timer.restart();
      }
    }
  }

  if (ecps_backend.channel_info.empty()) {
    co_return 0;
  }

  static uint64_t skip_counter = 0;
  skip_counter++;

  if (skip_counter % 5 != 0) {
    auto flnr_check = ecps_backend.share.m_NetworkFlow.FrameList.GetNodeFirst();
    if (flnr_check == ecps_backend.share.m_NetworkFlow.FrameList.dst) {
      co_return 0;
    }
  }

  std::unique_lock<std::timed_mutex> frame_list_lock(ecps_backend.share.frame_list_mutex, std::try_to_lock);
  if (!frame_list_lock.owns_lock()) {
    co_return 0;
  }

  uint64_t ctime = fan::event::now();
  uint64_t DeltaTime = ctime - ecps_backend.share.m_NetworkFlow.TimerLastCallAt;

  if (DeltaTime < 100000) {
    frame_list_lock.unlock();
    co_return 0;
  }

  ecps_backend.share.m_NetworkFlow.TimerLastCallAt = ctime;

  if (!rt) {
    co_return 0;
  }

  // The pacing smooths bursts, it must not hold the stream below what the encoder makes: the encoder can go over its
  // target (high frame rates, keyframes), and a pace below that only fills the queue until frames are thrown away.
  // So the rate is the target or what came out of the encoder over the last half second, whichever is higher
  static uint64_t rate_window_start = ctime;
  static uint64_t rate_window_bytes = send_debug.queued_bytes_total.load(std::memory_order_relaxed);
  static double encoder_bps = 0.0;
  if (ctime - rate_window_start >= 500000000ull) {
    uint64_t total = send_debug.queued_bytes_total.load(std::memory_order_relaxed);
    encoder_bps = (total - rate_window_bytes) * 8.0 / ((ctime - rate_window_start) / 1e9);
    rate_window_bytes = total;
    rate_window_start = ctime;
  }
  // The target counts the repair packets sent after each frame (stream_fec_t), what the encoder made doesn't. It is what the encoder is set to now: lowered for viewers who lose packets, the pace has to go down too
  double target_bps = ecps_backend.share_bitrate_now.load(std::memory_order_relaxed);
  if (target_bps <= 0) {
    target_bps = rt->screen_encoder.config_.bitrate;
  }
  double pace_bps = std::max(target_bps, encoder_bps * 1.12);

  double seconds_elapsed = static_cast<double>(DeltaTime) / 1000000000.0;
  // A big frame (a keyframe, or the first after a still screen: 640 KB at 30 Mb/s) is spread out. It went out on credit
  // before, half a second's worth at once and as fast as the network card takes it: more than a line or a router holds,
  // and viewers lost packets after each one. Faster than the stream's average it still has to be, the frames after it
  // wait behind it. An ordinary frame fits in what may go at once
  constexpr double peak = 2.5;
  double bits_to_add = seconds_elapsed * pace_bps * peak;

  auto& flow = ecps_backend.share.m_NetworkFlow;
  // at least what the peak needs between two passes, those are up to 8 ms apart
  flow.BucketSize = std::max<uint64_t>(64 * 1024 * 8, (uint64_t)(pace_bps * peak * 0.008));
  flow.Bucket = std::min(flow.Bucket + static_cast<int64_t>(bits_to_add), static_cast<int64_t>(flow.BucketSize));

  if (flow.FrameList.Usage() > 0) {
    send_debug_t::raise(send_debug.max_gap_us, DeltaTime / 1000);
  }

  // several frames can go in one tick, a late tick must not lower the frame rate. The limit is what the bitrate
  // budget holds, not a fixed packet count: a fixed count capped the upload at count x ticks per second
  const size_t max_chunks = std::clamp<size_t>(
    (size_t)std::max<int64_t>(flow.Bucket, 0) / (0x400 * 8) + 1, dynamic_config_t::get_adaptive_chunk_count(), 512);
  size_t chunks_left = max_chunks;
  auto pass_start = std::chrono::steady_clock::now();
  std::uint64_t pass_chunks = 0;
  bool bucket_stop = false;
  // A twentieth of a second of the stream may wait to go out, the voice waits behind it. Where the system takes the
  // packets at once nothing ever does
  const std::size_t line_limit = std::max<std::size_t>(48 * 1024, (std::size_t)(pace_bps / 8 / 20));
  auto line_full = [&] {
    return ecps_backend.share_congestion.line_full(ecps_backend.udp_client.unsent_bytes(), line_limit);
  };

  while (chunks_left > 0) {
    auto flnr = flow.FrameList.GetNodeFirst();
    if (flnr == flow.FrameList.dst) {
      break;
    }

    auto f = &flow.FrameList[flnr];

    uint8_t Flag = f->keyframe ? ecps_backend_t::ProtocolChannel::ScreenShare::StreamHeadFlag::KeyFrame : 0;
    if (ecps_backend.share_intra_refresh.load(std::memory_order_relaxed)) {
      Flag |= ecps_backend_t::ProtocolChannel::ScreenShare::StreamHeadFlag::IntraRefresh;
    }
    uint16_t Possible = (f->vec.size() / 0x400) + !!(f->vec.size() % 0x400);
    uint16_t sent_offset = f->SentOffset;

    bool blocked = false;
    for (; sent_offset < Possible && chunks_left > 0; sent_offset++, chunks_left--) {
      uintptr_t DataSize = std::min<uintptr_t>(f->vec.size() - sent_offset * 0x400, 0x400);
      if (line_full()) {
        blocked = true;
        break;
      }
      if (flow.Bucket < static_cast<int64_t>(DataSize * 8)) {
        bucket_stop = true;
        blocked = true;
        break;
      }
      if (co_await ecps_backend.write_stream(sent_offset, Possible, Flag, &f->vec[sent_offset * 0x400], DataSize)) {
        blocked = true;
        break;
      }
      flow.Bucket -= static_cast<int64_t>(DataSize * 8);
      ++pass_chunks;
      // at once, not after the loop: a send that fails ends the pass, the next one sent all of this one's packets again
      f->SentOffset = sent_offset + 1;
    }

    if (blocked || sent_offset < Possible) {
      break;
    }
    // the repair packets after the frame's own: a viewer rebuilds a lost packet from them without waiting for a resend
    uint16_t parity_count = stream_fec_t::parity_count(Possible);
    for (; f->ParitySent < parity_count && chunks_left > 0; f->ParitySent++, chunks_left--) {
      int64_t bits = (int64_t)(stream_fec_t::packet_bytes + sizeof(stream_fec_t::header_t)) * 8;
      if (line_full()) {
        blocked = true;
        break;
      }
      if (flow.Bucket < bits) {
        bucket_stop = true;
        blocked = true;
        break;
      }
      if (co_await ecps_backend.write_stream_parity((uint16_t)f->ParitySent, parity_count, Possible, f->keyframe, f->vec, f->MadeAt)) {
        blocked = true;
        break;
      }
      flow.Bucket -= bits;
      ++pass_chunks;
    }
    if (blocked || f->ParitySent < parity_count) {
      break;
    }
    flow.FrameList.unlrec(flnr);
    ++ecps_backend.share.frame_index;
    send_debug.sent.fetch_add(1, std::memory_order_relaxed);
    pacing_sent.mark(precise_now_ns());
  }

  if (pass_chunks || bucket_stop) {
    auto pass_us = (std::uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - pass_start).count();
    send_debug.passes.fetch_add(1, std::memory_order_relaxed);
    send_debug.chunks.fetch_add(pass_chunks, std::memory_order_relaxed);
    send_debug.send_us.fetch_add(pass_us, std::memory_order_relaxed);
    send_debug_t::raise(send_debug.max_send_us, pass_us);
    if (bucket_stop) {
      send_debug.bucket_stops.fetch_add(1, std::memory_order_relaxed);
    }
    else if (chunks_left == 0 && flow.FrameList.Usage() > 0) {
      send_debug.cap_stops.fetch_add(1, std::memory_order_relaxed);
    }
  }

  co_return 0;
}
