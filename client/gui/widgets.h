// Part of ecps_gui_t, included inside the struct by gui.h: the share button, drawn icons, icon and pill buttons, the splitter, the stream picture placement.

  struct stream_button_renderer_t {
    // Sharing is one action for the whole program and always goes into your own channel, so it doesn't depend on
    // which channel is selected, or on being in somebody else's
    static ecps_backend_t::Protocol_ChannelID_t own_channel();

    // Where sharing goes: the channel selected in the list when you are in it (any member can share into a channel),
    // else your own
    static ecps_backend_t::Protocol_ChannelID_t share_target();

    static void set_sharing(bool on);

    static const char* share_button_text(bool compact);

    // red stops, green starts, plain where another green one is in sight
    static std::uint32_t share_color(bool sharing, bool hovered);

    // the channel argument is only kept for the callers, the button acts on your own channel
    static bool render_stream_toggle_button(ecps_backend_t::Protocol_ChannelID_t,
      fan::vec2 button_size = fan::vec2(200.0f, 0), bool compact = false);

    static bool render_centered_stream_button(ecps_backend_t::Protocol_ChannelID_t channel_id,
      fan::vec2 available_area,
      fan::vec2 window_content_size,
      f32_t bottom_margin = 50.0f);
  };

  // the icons and the buttons that draw them are in fan (gui_base.ixx)
  using icon_e = gui::icon_e;
  using icon_style_e = gui::icon_button_style_t;

  struct network_frame_helper_t {
    #undef This
    #define This OFFSETLESS(this, ecps_gui_t, network_frame_helper) 
    // Zoom: Ctrl+wheel over the stream zooms at the mouse (in full screen the wheel alone does while the pen is off), dragging with the
    // middle button (or Ctrl+left) moves the zoomed picture, Ctrl+middle click (in full screen the middle button)
    // goes back to the whole picture
    f32_t zoom = 1.f;
    fan::vec2 offset = 0;
    static constexpr f32_t native_up_to = 1.01f; // an area this much bigger than the stream shows it at its own size. More left gaps around it

    // the picture's center (in the stream area) and half size as last placed
    fan::vec2 shown_position = 0;
    fan::vec2 shown_half = 0;
    // the own preview in the corner: being dragged, where the mouse took it, the mouse on it (no clicks to the stream)
    bool own_dragging = false;
    fan::vec2 own_grab = 0;
    bool own_hovered = false;
    // the wheel stays the preview's for a moment after a turn: a smaller one slides out from under the mouse, the next
    // turn then zoomed the stream instead
    std::chrono::steady_clock::time_point own_wheel_until{};
    // its place in the stream area (min == max: not shown), the black bars leave it out
    fan::vec2 own_min = 0, own_max = 0;

    void setup_network_frame(fan::vec2 available_area, bool fullscreen = false);
  }network_frame_helper;
  #undef This
  #define This this
