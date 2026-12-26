// Part of ecps_gui_t, included inside the struct by gui.h: the server connect dialog and the stream settings the panel edits.

  struct drop_down_server_t {
#undef This
#define This OFFSETLESS(this, ecps_gui_t, drop_down_server)

    void render() {

      bool contains_server = This->config.contains("server");
      static std::string ip = contains_server && This->config["server"].contains("ip") ? This->config["server"]["ip"] : "";
      static std::string port = contains_server && This->config["server"].contains("port") ? This->config["server"]["port"] : "";

      fan::json server_json = This->config.contains("server") ? This->config["server"] : fan::json();

      if (std::exchange(toggle_render_server_connect, false)) {
        gui::open_dialog("##server_connect");
      }
      if (gui::begin_dialog("##server_connect", icon_e::server, fan::tr("Connect to a server"))) {
        // each name right over its field
        gui::push_item_width(-1.f);
        gui::text_disabled(fan::tr("Address"));
        gui::input_text("##ip", &ip);
        gui::text_disabled(fan::tr("Port"));
        gui::input_text("##port", &port, gui::input_text_flags_chars_decimal);
        gui::pop_item_width();
        // a port is a number from 1 to 65535, anything else ended the program
        unsigned port_number = 0;
        auto [end, failed] = std::from_chars(port.data(), port.data() + port.size(), port_number);
        bool valid = !ip.empty() && failed == std::errc() && end == port.data() + port.size() && port_number > 0 && port_number < 65536;
        auto answer = gui::dialog_buttons(fan::tr("Connect"), fan::tr("Cancel"), valid);
        if (answer == gui::dialog_answer_e::yes) {
          {
            if (ip.size()) {
              server_json["ip"] = ip;
            }
            if (port.size()) {
              server_json["port"] = port;
            }
            if (ip.size() && port.size()) {
              ecps_backend.ip = ip;
              ecps_backend.port = std::stoul(port);
              This->backend_queue([=]() -> fan::event::task_t {
                auto connected = co_await ecps_expected(ecps_backend.connect(ip, string_to_number(port)));
                if (!connected || !*connected) {
                  gui::notify("Could not connect to the server", gui::notice_e::problem, ip + ":" + port);
                  co_return;
                }
                if (auto logged = co_await ecps_expected(ecps_backend.login()); !logged) {
                  co_return;
                }
                (void)co_await ecps_expected(ecps_backend.request_channel_list());
                });
            }
          }

          This->write_to_config("server", server_json);
        }
        if (answer != gui::dialog_answer_e::none) {
          gui::close_current_popup();
        }
        gui::end_dialog();
      }
    }

    bool toggle_render_server_connect = false;
  }drop_down_server;

  struct stream_settings_t {
    int selected_scaling_quality = 4; // Lanczos
    int selected_resolution = 0;
    int framerate = 30;
    int selected_encoder = 0;
    int selected_decoder = 0;
    int input_control = 0;
    // 0 is Custom, otherwise an entry of stream_presets (gui/stream_presets.h). Picking one sets resolution, frame
    // rate, bitrate, codec, sharp text, lossless and scaling together; changing any of them by hand goes back to Custom
    int preset = 0;
    bool show_in_stream_view = false;
    bool share_audio = false;
    bool play_audio = true;
    f32_t audio_volume = 1.f;
    // brings the stream's sound to about the level of the voices (a game is often mixed much quieter than speech)
    bool audio_level = true;

    std::string voice_device;
    f32_t voice_gain = 1.f;
    f32_t voice_threshold = 0.02f;
    f32_t voice_volume = 1.f;
    // chat message, join and leave sounds, 0 is off
    f32_t notify_volume = 1.f;
    std::string voice_output;
    // what the picked ones are called, shown while the system doesn't tell of them
    std::string voice_device_name;
    std::string voice_output_name;
    bool voice_echo_cancel = false;
    bool voice_noise_suppress = true;
    // evens out how loud each of the others is, so a quiet one and a loud one come to about the same level
    bool voice_normalize = false;
    // the voice goes out only while the Push to talk key is held
    bool voice_push_to_talk = false;
    // bits a second of the voice and of the shared sound
    int voice_bitrate = voice_chat_t::default_bitrate;
    int share_bitrate = audio_share_t::default_bitrate;

    bool share_camera = false;
    std::string camera_device;

    struct audio_device_settings_t {
      f32_t gain = 1.f;
      bool exclude_discord = true;
    };
    // loopback device to record, empty follows the default output
    std::string audio_device;
    // remembered per device id
    std::map<std::string, audio_device_settings_t> audio_devices;

    f32_t bitrate_mbps = 10;
    bool use_adaptive_bitrate = true;
    int bitrate_mode = 0;
    // Automatic goes up to this for a hard picture
    f32_t max_bitrate_mbps = 40;

    f32_t settings_panel_width = 350.0f;
    bool is_resizing = false;

    bool p_open = false;
  }stream_settings;
