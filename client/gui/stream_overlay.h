// Part of ecps_gui_t, included inside the struct by gui.h: the toolbar and the text over the stream, the debug tab, the host pointer.

  // The bottom toolbar of the stream view (start/stop, settings, fullscreen). It is drawn at the bottom of the
  // stream area, over the picture, and fades out unless the mouse is near the bottom or there is no picture, so
  // the stream gets the whole height. Call it inside the stream child, no window or focus tricks of its own
  // The people of the channel small at the stream: their pictures and names, who speaks, shares or is muted. A bar
  // along the top or bottom edge, or a list or row floating where it was dragged. Off until switched on
  enum { people_bar, people_list, people_row };
  static constexpr f32_t people_text = 0.75f; // of the usual text size, times people_scale
  bool people_on = false;
  int people_shape = people_bar;
  int people_floating = people_list; // what a bar dragged off its edge becomes
  bool people_bottom = false;        // the bar's edge
  bool people_names = true;
  f32_t people_scale = 1.f;
  fan::vec2 people_at = fan::vec2(0.f, 0.35f); // 0 to 1 over the stream area
  bool people_dragging = false;
  fan::vec2 people_grab = 0.f;
  std::string people_tip;
  std::unordered_map<std::uint32_t, f32_t> people_levels;

  bool people_shown() const;
  // the room the bar takes from the stream, 0 when it isn't one
  f32_t people_bar_height() const;
  // -1 hides them
  void set_people_shape(int shape);
  // docked: the area is the bar's own place, not the stream
  void render_people(fan::vec2 area_min, fan::vec2 area_max, bool docked);


  void render_stream_toolbar();


  // the up and down volume slider that comes up over the toolbar's speaker
  void render_stream_volume_popup(fan::vec2 icon_at, f32_t icon_size);


  // what the stream view says while there is no picture
  void render_stream_empty_hint(fan::vec2 area);


  // Numbers about the stream and the program. Drawn only while this tab is open, read from counters the stream
  // threads already keep, and the ones that need two samples are worked out once a second. No locks the stream uses
  struct debug_sample_t {
    // one value a second, the newest is the one before head
    struct history_t {
      void push(f32_t value);
      std::array<f32_t, 90> values{};
      std::size_t head = 0;
    };
    std::chrono::steady_clock::time_point at{};
    std::uint64_t view_packets = 0, view_bytes = 0, share_packets = 0, share_bytes = 0, decoded = 0, assembled = 0;
    f32_t view_kbps = 0, view_pps = 0, share_kbps = 0, share_pps = 0, decoded_fps = 0, assembled_fps = 0;
    std::size_t voices = 0;
    std::uint64_t share_frames = 0;
    f32_t share_fps = 0;
    history_t view_kbps_history, decoded_fps_history, share_kbps_history, share_fps_history, ping_history;
    // ECPS's GPU memory in MB (fan::graphics::get_vram_usage), 0 while the driver can't tell
    history_t vram_mb_history;
    // the whole card's (every program's) GPU memory in MB, 0 while unknown (NVIDIA only)
    history_t card_vram_mb_history;
  }debug_sample;

  // The rates need two samples, so they are worked out once a second from counters the stream threads already
  // keep. Cheap enough to run every frame, the top bar and the stats overlay show them too
  void update_debug_sample();


  // ---- performance in the log -------------------------------------------------------------------------------
  // One line every 30 s while sharing or watching, with what each step takes, and a warning (at most once a minute
  // of each kind) when something holds the stream back, saying where. Runs once a second, from update_debug_sample.
  // The viewer's line is the one that tells a slow stream apart: frames that never arrive (network, server) or
  // frames that arrive but are not decoded in time (this computer)
  struct perf_log_t {
    std::chrono::steady_clock::time_point summary_at = std::chrono::steady_clock::now();
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> warned_at;
    int share_slow_seconds = 0;
    int decode_behind_seconds = 0;
    int draw_behind_seconds = 0;
    // the screen's new frames: counts read from the encoder each second, the last second's rate, and sums for the summary
    std::uint64_t seen_new_frames = 0, seen_wait_ns = 0;
    f32_t screen_fps = 0.f, screen_ms = 0.f;
    std::uint64_t sum_new_frames = 0, sum_wait_ns = 0;
    std::uint64_t frame_total = 0, frame_drop = 0, packet_total = 0, packet_drop = 0;
    std::uint64_t keyframe_waits = 0, queue_full = 0, decode_failed = 0;
    // how the watched stream comes in, for the dot in the stream's bar: -1 not watching, 0 good, 1 some loss or
    // a slow ping, 2 bad. With the last second's loss behind it
    int quality = -1;
    f32_t quality_frame_loss = 0.f, quality_packet_loss = 0.f;
    // send_debug summed (or the most) since the last summary
    std::uint64_t queued = 0, sent = 0, flushed = 0, backlog_idrs = 0, lock_misses = 0, passes = 0, chunks = 0,
      cap_stops = 0, bucket_stops = 0, send_us = 0, max_send_us = 0, max_gap_us = 0, max_queue = 0;
  } perf_log;

  // once a second: what the sending did, with a warning when frames were thrown away
  void perf_collect_send(bool sharing);


  void perf_warn(const std::string& kind, const std::string& text);


  void perf_log_tick();


  void render_debug_tab();


  // The pointer of the computer that shares, drawn over the picture. The capture doesn't contain it (on Windows),
  // the host sends where it is and whether it is showing, so a pointer the host hides is hidden here too
  void draw_host_cursor();

