// State and small helpers of the top bar. The drawing itself lives in top_bar_component.h.

  // through Gui so the bar's template body does not need the complete render_thread_t while it is being defined
  auto gui_rt() { return ::get_render_thread(); }

  void save_ui_config();

  // on: a new version found is installed by itself and the program restarts into it, also while you share your
  // screen (the restart stops the stream)
  bool auto_update = false;
  void update_automatically();

  // on: the bar and the tabs leave the Stream View and show again near the top edge. Off pins them back in place
  void set_ui_autohide(bool on);

  // how far the overlays in the stream area move down while the bar is shown over it
  f32_t stream_top_offset() const {
    return ui_autohide ? autohide_alpha * (gui::get_frame_height() + 18.f) : 0.f;
  }

  // A channel stays selected whenever there is one to select: if the selection is gone (nothing picked yet, or the
  // channel closed), yours is taken, else the first one this client is in
  void update_selected_channel();

  // When the channel ticked "Join automatically" has someone sharing, its stream is shown without a click
  void update_auto_show();
  std::unordered_set<std::uint32_t> auto_shown;

  bool autohide_bar_active = false;

  bool ui_autohide = false;
  // the screen y the auto-hide bar reaches down to while it shows (as much as it has come in), 0 while hidden. The side
  // panels start under it so it does not cover their tabs
  f32_t autohide_bar_bottom = 0.f;
  f32_t autohide_alpha = 0.f;
  std::chrono::steady_clock::time_point autohide_visible_until;

  // one line whenever the sizes the UI is laid out with change: the window, what imgui thinks the display is,
  // its framebuffer scale and the main viewport. They have to agree, a stretched picture means one of them doesn't
  void report_display_sizes();
  std::array<f32_t, 8> last_display_sizes{};
