// Part of ecps_gui_t, included inside the struct by gui.h: the list of servers and the stream settings the panel edits.

  struct drop_down_server_t {
#undef This
#define This OFFSETLESS(this, ecps_gui_t, drop_down_server)

    void render();

    bool toggle_render_server_connect = false;

    // config "servers": [{"name", "ip", "port"}]. "server" is the one of them connected to at the start, the last one picked
    std::vector<server_list::server_t> servers;
    void load(const std::string& ip, const std::string& port);
    void save();
    void switch_to(const server_list::server_t& server);
    // the name it has in the list, else its address
    std::string current_name() const;

    enum class view_e { list, form, remove } view = view_e::list;
    int at = -1; // the one in the form or asked about, -1 a new one
    server_list::server_t input;
    void render_list();
    void render_form();
    void render_remove();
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
