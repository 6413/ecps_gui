// Part of ecps_gui_t, included inside the struct by gui.h: full screen, the fps counter, the channel flags.

  // packets lost on the way here in the last second: the sharer sends less for a while (share_congestion_t)
  void report_viewer_loss(std::uint8_t percent);

  void request_idr_reset();

  // Full screen: the panel at the right pushed against the edge hides, like the sides of the normal view. A tab at
  // the edge (shown with the mouse near) brings it back, clicked or dragged out
  bool fullscreen_panel_hidden = false;
  bool fullscreen_edge_was_active = false;
  bool fullscreen_grip_was_active = false;
  f32_t fullscreen_drag_width = 0.f;
  bool fullscreen_left_was_active = false;
  f32_t fullscreen_left_drag = 0.f;
  f32_t fullscreen_grip_alpha = 0.f;

  // the mini player's window has no title bar: dragged by the picture. A double click or the button goes back
  bool mini_dragging = false;
  fan::vec2 mini_grab = 0;
  // resizing by an edge: which ones (1 left, 2 right, 4 top, 8 bottom, 0 none), and the mouse and window when it began
  int mini_resize_edges = 0;
  fan::vec2 mini_resize_mouse = 0;
  fan::vec2 mini_resize_pos = 0;
  fan::vec2 mini_resize_size = 0;

  void render_mini_player();

  void render_fullscreen_stream();

  // the panels docked on the left side, in their own window left of the stream
  void render_fullscreen_left_panel(fan::vec2 pos, fan::vec2 size);

  // the hidden panel's tab on the right edge: seen with the mouse near it, a click shows the panel, dragging it out
  // shows it as wide as it was dragged
  void render_fullscreen_grip(fan::vec2 area);

  void render_fps_counter(f32_t stream_width, f32_t font_size = 15.f);

  // what the host tells the channel it allows: mouse and keyboard while streaming, MIDI whenever
  std::uint8_t wanted_channel_flags() const;

  // sends the flags of every channel we host when they changed, and again every 10 s in case the server lost them
  void update_channel_flags();

  void send_input_control_flag();
