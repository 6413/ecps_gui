// Part of ecps_gui_t, included inside the struct by gui.h: the share preview made from the captured frames.
  // ---- the preview from the frames that are shared ------------------------------------------------------------
  // While sharing, the preview is made from the very frames that go out (on Windows after the HDR tone mapping),
  // so it shows exactly what the viewers get. The encode thread makes a small copy a few times a second, about the
  // size the preview is drawn at, each pixel the average of the frame pixels it covers so text stays readable

  // how bright an HDR screen is shared, for the captures that can change it (not on the Linux desktop)
  void apply_hdr_light(auto& capture) {
    if constexpr (requires { capture.hdr_exposure; }) {
      capture.hdr_exposure = hdr_exposure;
    }
  }
  // its slider, in the Advanced fold: only while an HDR screen is shared
  void render_hdr_light();

  bool preview_own_share = false;
  f32_t hdr_exposure = 1.f;                          // how bright a tone mapped HDR screen comes out (Windows)
  int preview_fps = 5;                               // how often the preview is updated
  std::atomic<bool> capture_preview_wanted {false};
  // set by the encode thread when the shared window closed; the gui stops the share on the next frame
  std::atomic<bool> stream_source_lost {false};
  std::atomic<bool> stream_capture_failed {false}; // the screen could not be opened (Linux: the share dialog failed or was cancelled)
  std::atomic<int> capture_preview_width {960};     // the width the preview is drawn at, the copy is made about that wide

  std::mutex capture_preview_mutex;
  std::vector<std::uint8_t> capture_preview_pixels;
  fan::vec2i capture_preview_size;
  std::atomic<std::uint64_t> capture_preview_seq {0};
  std::atomic<std::int64_t> capture_preview_stamp_ms {0};
  std::chrono::steady_clock::time_point capture_preview_at; // the encode thread's alone
  std::vector<std::uint8_t> capture_preview_back;           // the encode thread's alone, swapped in when filled

  fan::graphics::image_t capture_preview_image;
  fan::vec2 capture_preview_shown_size;
  std::uint64_t capture_preview_shown_seq = 0;

  static std::int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  // the encode thread asks before it spends anything on a copy: true a few times a second while the preview shows
  bool capture_preview_due();

  void store_capture_preview(const std::uint8_t* frame, std::int64_t width, std::int64_t height, std::int64_t line_size);

  // frame is BGRA, sRGB like any screen picture
  void store_capture_preview_now(const std::uint8_t* frame, std::int64_t width, std::int64_t height, std::int64_t line_size);

  // a copy came in the last second: the capture is running
  bool capture_preview_recent() const {
    return capture_preview_seq.load() != 0 && steady_ms() - capture_preview_stamp_ms.load() < 1000;
  }

  static fan::graphics::image_load_properties_t smooth_image() {
    return {.min_filter = fan::graphics::image_filter_e::linear, .mag_filter = fan::graphics::image_filter_e::linear};
  }

  // the preview's frame rate, under the preview switch
  void render_preview_fps();

  // the newest copy, false when there is none to draw
  bool draw_captured_preview();
