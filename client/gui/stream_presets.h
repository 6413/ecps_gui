// Part of ecps_gui_t, included inside the struct by gui.h: one pick that sets every stream option, and keeps the
// choice. A preset is only the starting point: changing any of its options by hand turns the row back to Custom.

  struct stream_preset_t {
    const char* name;
    const char* tip;
    int width;        // only when the shared source's size isn't known yet: the height is the preset's real choice
    int height;       // the short side: the width follows the source's shape, so nothing is stretched
    int fps;
    int bitrate_mode; // 0 automatic, 1 Mbit/s
    f32_t bitrate_mbps;
    int codec;        // codec_config_t::codec_type_e: 0 H.264, 1 HEVC, 2 AV1
    bool sharp_text;
    bool lossless;
    int scaling;      // codec_config_t::scaling_quality_e
  };

  // 0 is not a preset: it keeps whatever the rows below say. The rest set all of them together. Saved by name, so
  // the order can change
  inline static constexpr stream_preset_t stream_presets[] = {
    {"Custom", "Use the settings below as they are", 0, 0, 0, 0, 0.f, 0, false, false, 4},
    {"Low bandwidth", "720p, 30 fps, 2.5 Mbit/s, H.264", 1280, 720, 30, 1, 2.5f, 0, false, false, 4},
    {"Performance", "720p, 60 fps, 6 Mbit/s, H.264", 1280, 720, 60, 1, 6.f, 0, false, false, 4},
    {"Balanced", "1080p, 60 fps, automatic bitrate, H.264", 1920, 1080, 60, 0, 10.f, 0, false, false, 4},
    {"High quality", "1080p, 60 fps, 15 Mbit/s, HEVC", 1920, 1080, 60, 1, 15.f, 1, false, false, 4},
    {"AV1", "1080p, 60 fps, 12 Mbit/s, AV1", 1920, 1080, 60, 1, 12.f, 2, false, false, 4},
    {"Sharp text", "1080p, 60 fps, 20 Mbit/s, HEVC 4:4:4", 1920, 1080, 60, 1, 20.f, 1, true, false, 4},
    {"Lossless", "1080p, 60 fps, HEVC 4:4:4 at QP 0, very high bitrate", 1920, 1080, 60, 1, 15.f, 1, true, true, 4},
  };
  inline static constexpr int stream_preset_count = (int)(sizeof(stream_presets) / sizeof(stream_presets[0]));

  // the saved preset: by name, or the number older versions saved (their order, before Performance moved up)
  static int stream_preset_from_config(const fan::json& stream);

  // 4:4:4 (Sharp text, Lossless) is made only by NVIDIA's encoder: elsewhere the picture goes out in normal colour
  bool can_encode_444();

  // the shared source's size (screen, window or camera), landscape. 0 while not known
  fan::vec2i stream_source_size();

  // the source the preset's size was last worked out for: when what is shared changes shape, the size follows
  fan::vec2i preset_sized_for{0, 0};

  // the preset's height with the source's own shape, never bigger than the source: a 21:9 screen stays 21:9, a
  // 720p window isn't blown up to 1080p. Even numbers, encoders want them
  fan::vec2i stream_preset_size(const stream_preset_t& preset, fan::vec2i source);

  void apply_preset_size(const stream_preset_t& preset);

  // a preset in use and the shared source changed size (another window, another monitor): the size follows it.
  // True when it changed something
  bool follow_preset_source();

  void apply_stream_preset(int index);

  void render_stream_preset_row();
