// render_thread_t's constructor, compiled in the module (ecps_app.ixx). Compiled in a source that imports the
// module, building the class's member initializers from it crashed MSVC (C1001)

render_thread_t::render_thread_t() {
    fan::print("startup: window and graphics ready at " + std::to_string(startup_ms()) + " ms");
    // the old version's window is still on the screen, this one shows when it takes its place (run_render_thread)
    if (ecps_gui.takes_over()) {
      engine.window.flags |= fan::window_t::flags::hidden;
  #if defined(_WIN32)
      updater_t::window_animation((std::uintptr_t)engine.window.get_win32_handle(), false);
  #endif
    }
    window_icon = engine.image_load("icons/ecps_logo.png");

    request_precise_timers();
    // started again by the in-app update (it leaves this file for the new process): the window comes back without
    // taking the focus from what the user is doing. A start by hand shows it focused as usual
    {
      std::error_code ec;
      if (std::filesystem::exists(updater_t::restarted_file, ec)) {
        engine.window.set_focus_on_show(false);
      }
    }
    engine.set_window_name("ECPS - Every Communication Program Sucks");    // image_load is async now, so read the icon pixels synchronously for glfw
    if (auto icon = fan::image::load_owned("icons/ecps_logo.png"); icon.valid() && icon.channels == 4) {
      fan::image::info_t icon_info;
      icon_info.data = icon.data.get();
      icon_info.size = fan::vec2i(icon.size.x, icon.size.y);
      icon_info.channels = icon.channels;
      engine.set_window_icon(icon_info);
    }

  #if defined(FAN_WEB)
    screen_encoder.open(); // costs nothing there, and asks the browser for the cameras
  #else
    // the encoder itself opens with the first capture, on the encode thread: opened here, it took 190 ms of the start
    // and the first share replaced it anyway. Only what its open would set
    screen_encoder.config_.rate_control = codec_config_t::VBR;
    screen_encoder.config_.bitrate = 10000000;
  #endif
    screen_encoder.set_user_resolution(1280, 720);

    if (!screen_decoder.open()) {
      fan::print("Failed to open modern decoder");
    }
    fan::print("startup: video decoder opened at " + std::to_string(startup_ms()) + " ms");
    // the preview decodes on the graphics card again on Linux too: it ran the card out of memory there (the watched
    // picture lost its colour plane) while each decoder made its own CUDA context and the preview was full size. The
    // decoders now share one context and the preview's pictures come out small (decode_own_frame sets the size)
    if (!own_decoder.open()) {
      fan::print("Failed to open the own preview decoder");
    }
    fan::print("startup: preview decoder opened at " + std::to_string(startup_ms()) + " ms");
    screen_decoder.reload_codec_cb = [this]() {
      ecps_gui.request_idr_reset();
    };
  }
